#include "pch.h"

// Corresponding
#include "Rendering/PageOverlayRenderer.h"

// Project
#include "Core/ExternalUriPolicy.h"

// Standard C++
#include <algorithm>
#include <cstddef>

// Windows SDK / WinRT
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>

namespace foundation = winrt::Windows::Foundation;
namespace media      = winrt::Microsoft::UI::Xaml::Media;

namespace winrt::urPDF::implementation
{
    std::optional<PageElementParts> TryGetPageElementParts(xaml::UIElement const& element)
    {
        auto border = element ? element.try_as<controls::Border>() : nullptr;
        auto content = border ? border.Child().try_as<controls::Grid>() : nullptr;
        if (!content || content.Children().Size() != 4) { return std::nullopt; }

        // Keep the template's child order in one place; Image is replaced in
        // this slot without replacing the Grid or the overlay above it.
        auto image = content.Children().GetAt(0).try_as<controls::Image>();
        auto tiles = content.Children().GetAt(1).try_as<controls::Canvas>();
        auto selection = content.Children().GetAt(2).try_as<winrt::urPDF::TextSelectionLayer>();
        auto overlay = content.Children().GetAt(3).try_as<controls::Canvas>();
        const bool hasSelectionCanvases = selection && selection.Children().Size() == 3;
        auto imageAreas = hasSelectionCanvases ? selection.Children().GetAt(0).try_as<controls::Canvas>() : nullptr;
        auto searchHighlights = hasSelectionCanvases ? selection.Children().GetAt(1).try_as<controls::Canvas>() : nullptr;
        auto highlights = hasSelectionCanvases ? selection.Children().GetAt(2).try_as<controls::Canvas>() : nullptr;
        if (!image || !tiles || !imageAreas || !searchHighlights || !highlights || !overlay) { return std::nullopt; }
        return PageElementParts{ border, content, image, tiles, selection, imageAreas, searchHighlights, highlights, overlay };
    }

    xaml::UIElement GetPageElementForTextSelectionLayer(winrt::urPDF::TextSelectionLayer const& layer)
    {
        auto content = layer.Parent().try_as<controls::Grid>();
        return content ? content.Parent().try_as<controls::Border>() : nullptr;
    }

    bool IsPointerOverPageText(PageOverlayElement const& entry,
        winrt::urPDF::TextSelectionLayer const& layer, xaml::Input::PointerRoutedEventArgs const& args)
    {
        const auto binding = entry.state.CurrentBinding();
        auto const& mapping = entry.state.Mapping();
        auto session = entry.session.lock();
        if (!binding || !mapping || !session || binding->pageIndex < 0
            || static_cast<std::size_t>(binding->pageIndex) >= session->m_pageText.size()) { return false; }
        auto const& slot = session->m_pageText[binding->pageIndex];
        if (slot.State() != urpdf::PageTextState::ready) { return false; }

        const auto position = args.GetCurrentPoint(layer).Position();
        const urpdf::ElementPoint point{ position.X, position.Y };
        if (mapping->IsElementPointInsidePage(point) != true) { return false; }
        const auto pdfPoint = mapping->ElementToPdfPoint(point);
        return pdfPoint && urpdf::IsOverText(slot.Text(), *pdfPoint);
    }

    void UpdatePageTextCursor(winrt::urPDF::TextSelectionLayer const& layer,
        PageOverlayElement const* entry, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (args.Pointer().PointerDeviceType() == winrt::Microsoft::UI::Input::PointerDeviceType::Touch) { return; }
        winrt::get_self<winrt::urPDF::implementation::TextSelectionLayer>(layer)->SetTextCursor(
            entry && IsPointerOverPageText(*entry, layer, args));
    }

    void UpdatePageOverlayClip(PageElementParts const& parts, std::optional<urpdf::PageCoordinateMapping> const& mapping)
    {
        foundation::Rect bounds{};
        if (mapping)
        {
            const auto rect = mapping->BitmapRect();
            bounds = { static_cast<float>(rect.x), static_cast<float>(rect.y),
                static_cast<float>(rect.width), static_cast<float>(rect.height) };
        }
        else
        {
            winrt::get_self<winrt::urPDF::implementation::TextSelectionLayer>(parts.selection)->SetTextCursor(false);
        }
        parts.tiles.Clip().as<media::RectangleGeometry>().Rect(bounds);
        parts.selection.Clip().as<media::RectangleGeometry>().Rect(bounds);
        parts.overlay.Clip().as<media::RectangleGeometry>().Rect(bounds);
    }

    void ClearPageOverlay(PageElementParts const& parts, PageOverlayElement* entry)
    {
        parts.imageAreas.Children().Clear();
        parts.searchHighlights.Children().Clear();
        parts.highlights.Children().Clear();
        parts.overlay.Children().Clear();
        if (entry)
        {
            entry->linkAreasBuilt = false;
            entry->imageAreasBuilt = false;
            entry->searchHighlightsBuilt = false;
            entry->selectionBuilt = false;
        }
    }

    void ClearPageElement(PageElementParts const& parts, PageOverlayElement* entry)
    {
        parts.image.Source(nullptr);
        ClearPageOverlay(parts, entry);
        UpdatePageOverlayClip(parts);
        parts.border.Opacity(0.65);
    }

    static void StyleSelectedImage(controls::Border const& area, bool useWindowsAccentColor)
    {
        auto resources = xaml::Application::Current().Resources();
        const wchar_t* borderKey = useWindowsAccentColor ? L"PageImageSelectionBorderStyle" : L"PageImageSelectionBlueBorderStyle";
        const wchar_t* fillKey = useWindowsAccentColor ? L"PageImageSelectionFillStyle" : L"PageImageSelectionBlueFillStyle";
        area.Style(resources.Lookup(winrt::box_value(borderKey)).as<xaml::Style>());
        area.Child().as<xaml::Shapes::Rectangle>().Style(resources.Lookup(winrt::box_value(fillKey)).as<xaml::Style>());
    }

    void ApplyPageImageSelectionStyle(controls::Canvas const& canvas, bool useWindowsAccentColor)
    {
        for (auto const& child : canvas.Children())
        {
            auto area = child.as<controls::Border>();
            if (area.Child()) { StyleSelectedImage(area, useWindowsAccentColor); }
        }
    }

    void DrawPageImageAreas(controls::Canvas const& canvas, urpdf::PageCoordinateMapping const& mapping,
        PdfDocumentSession const& session, int32_t pageIndex, bool useWindowsAccentColor)
    {
        auto children = canvas.Children();
        if (pageIndex < 0
            || static_cast<std::size_t>(pageIndex) >= session.m_pageText.size()
            || session.m_pageText[pageIndex].State() != urpdf::PageTextState::ready)
        {
            children.Clear();
            return;
        }

        auto const& images = session.m_pageText[pageIndex].Text().images;
        if (images.empty())
        {
            children.Clear();
            return;
        }

        std::uint32_t count = 0;
        for (auto const& image : images)
        {
            const auto rect = mapping.PdfToElementRect(image.bounds);
            if (!rect) { continue; }

            auto area = count < children.Size()
                ? children.GetAt(count).as<controls::Border>() : nullptr;
            if (!area)
            {
                area = controls::Border();
                children.Append(area);
            }
            area.Width(rect->width);
            area.Height(rect->height);
            controls::Canvas::SetLeft(area, rect->x);
            controls::Canvas::SetTop(area, rect->y);
            xaml::Automation::AutomationProperties::SetName(area, L"Image " + winrt::to_hstring(image.index + 1));

            const bool selected = session.m_selectedImage
                && session.m_selectedImage->page == pageIndex
                && session.m_selectedImage->imageIndex == image.index;
            if (selected)
            {
                if (!area.Child()) { area.Child(xaml::Shapes::Rectangle()); }
                StyleSelectedImage(area, useWindowsAccentColor);
            }
            else
            {
                area.Style(nullptr);
                area.Child(nullptr);
            }
            ++count;
        }
        while (children.Size() > count) { children.RemoveAtEnd(); }
    }

    void DrawPageSearchMatches(controls::Canvas const& canvas, urpdf::PageCoordinateMapping const& mapping,
        PdfDocumentSession const& session, int32_t pageIndex)
    {
        auto children = canvas.Children();
        const auto range = session.m_search.PageMatchesRange(pageIndex);
        if (range.Empty())
        {
            children.Clear();
            return;
        }

        auto resources = xaml::Application::Current().Resources();
        const auto matchStyle = resources.Lookup(winrt::box_value(L"PageSearchMatchRectangleStyle")).as<xaml::Style>();
        const auto activeStyle = resources.Lookup(winrt::box_value(L"PageActiveSearchMatchRectangleStyle")).as<xaml::Style>();
        auto const& matches = session.m_search.Matches();
        const auto activeIndex = session.m_search.ActiveMatchIndex();
        const std::size_t end = (std::min)(range.end, matches.size());

        std::uint32_t count = 0;
        for (std::size_t matchIndex = range.begin; matchIndex < end; ++matchIndex)
        {
            const bool isActive = activeIndex && *activeIndex == matchIndex;
            auto const& style = isActive ? activeStyle : matchStyle;
            for (auto const& bounds : matches[matchIndex].rects)
            {
                const auto rect = mapping.PdfToElementRect(bounds);
                if (!rect) { continue; }

                auto highlight = count < children.Size()
                    ? children.GetAt(count).as<xaml::Shapes::Rectangle>() : nullptr;
                if (!highlight)
                {
                    highlight = xaml::Shapes::Rectangle();
                    children.Append(highlight);
                }
                if (highlight.Style() != style)
                {
                    highlight.Style(style);
                }
                highlight.Width(rect->width);
                highlight.Height(rect->height);
                controls::Canvas::SetLeft(highlight, rect->x);
                controls::Canvas::SetTop(highlight, rect->y);
                ++count;
            }
        }
        while (children.Size() > count) { children.RemoveAtEnd(); }
    }

    xaml::Style PageSelectionStyle(bool useWindowsAccentColor)
    {
        const wchar_t* styleKey = useWindowsAccentColor
            ? L"PageSelectionAccentRectangleStyle"
            : L"PageSelectionBlueRectangleStyle";
        return xaml::Application::Current().Resources().Lookup(winrt::box_value(styleKey)).as<xaml::Style>();
    }

    void ApplyPageSelectionStyle(controls::Canvas const& canvas, bool useWindowsAccentColor)
    {
        auto children = canvas.Children();
        if (children.Size() == 0) { return; }

        const auto style = PageSelectionStyle(useWindowsAccentColor);
        for (auto const& child : children)
        {
            if (auto highlight = child.try_as<xaml::Shapes::Rectangle>(); highlight && highlight.Style() != style)
            {
                highlight.Style(style);
            }
        }
    }

    void DrawPageSelection(controls::Canvas const& canvas, urpdf::PageCoordinateMapping const& mapping,
        PdfDocumentSession const& session, int32_t pageIndex, bool useWindowsAccentColor)
    {
        auto children = canvas.Children();
        auto const& selection = session.m_textSelection;
        const auto carets = selection ? urpdf::PageSelectionCarets(*selection, pageIndex) : std::nullopt;
        if (!carets || pageIndex < 0
            || static_cast<std::size_t>(pageIndex) >= session.m_pageText.size()
            || session.m_pageText[pageIndex].State() != urpdf::PageTextState::ready)
        {
            children.Clear();
            return;
        }

        const auto style = PageSelectionStyle(useWindowsAccentColor);
        auto const& text = session.m_pageText[pageIndex].Text();
        std::uint32_t count = 0;
        for (auto const& bounds : urpdf::SelectionRects(text, carets->first, carets->second))
        {
            const auto rect = mapping.PdfToElementRect(bounds);
            if (!rect) { continue; }

            auto highlight = count < children.Size()
                ? children.GetAt(count).as<xaml::Shapes::Rectangle>() : nullptr;
            if (!highlight)
            {
                highlight = xaml::Shapes::Rectangle();
                highlight.Style(style);
                children.Append(highlight);
            }
            else if (highlight.Style() != style)
            {
                highlight.Style(style);
            }
            highlight.Width(rect->width);
            highlight.Height(rect->height);
            controls::Canvas::SetLeft(highlight, rect->x);
            controls::Canvas::SetTop(highlight, rect->y);
            ++count;
        }
        while (children.Size() > count) { children.RemoveAtEnd(); }
    }

    winrt::fire_and_forget LaunchExternalUriAsync(std::string utf8Uri)
    {
        try
        {
            const auto checked = urpdf::TryGetLaunchableExternalUri(utf8Uri);
            if (!checked) { co_return; }
            foundation::Uri uri{ winrt::to_hstring(*checked) };
            if (!urpdf::IsAllowedExternalScheme(winrt::to_string(uri.SchemeName()))) { co_return; }
            co_await winrt::Windows::System::Launcher::LaunchUriAsync(uri);
        }
        catch (...)
        {
#ifdef _DEBUG
            OutputDebugStringW(L"urPDF: external link could not be opened.\n");
#endif
        }
    }
}
