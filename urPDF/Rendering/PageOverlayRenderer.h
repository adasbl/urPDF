#pragma once

// Project
#include "Core/PageCoordinateMapping.h"
#include "Core/PageOverlayState.h"
#include "Rendering/PageRenderTypes.h"
#include "Rendering/PdfDocumentSession.h"
#include "TextSelectionLayer.h"

// Standard C++
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>

namespace winrt::urPDF::implementation
{
    namespace xaml     = winrt::Microsoft::UI::Xaml;
    namespace controls = winrt::Microsoft::UI::Xaml::Controls;

    struct PageOverlayElement
    {
        urpdf::PageOverlayState state;
        std::weak_ptr<PdfDocumentSession> session;
        std::optional<PageBitmap> bitmap;
        xaml::FrameworkElement::SizeChanged_revoker sizeChangedRevoker;
        bool linkAreasBuilt{ false };
        bool imageAreasBuilt{ false };
        bool searchHighlightsBuilt{ false };
        bool selectionBuilt{ false };
    };

    struct PageElementParts
    {
        controls::Border border{ nullptr };
        controls::Grid content{ nullptr };
        controls::Image image{ nullptr };
        controls::Canvas tiles{ nullptr };
        winrt::urPDF::TextSelectionLayer selection{ nullptr };
        controls::Canvas imageAreas{ nullptr };
        controls::Canvas searchHighlights{ nullptr };
        controls::Canvas highlights{ nullptr };
        controls::Canvas overlay{ nullptr };
    };

    std::optional<PageElementParts> TryGetPageElementParts(xaml::UIElement const& element);
    xaml::UIElement GetPageElementForTextSelectionLayer(winrt::urPDF::TextSelectionLayer const& layer);
    bool IsPointerOverPageText(PageOverlayElement const& entry,
        winrt::urPDF::TextSelectionLayer const& layer, xaml::Input::PointerRoutedEventArgs const& args);
    void UpdatePageTextCursor(winrt::urPDF::TextSelectionLayer const& layer,
        PageOverlayElement const* entry, xaml::Input::PointerRoutedEventArgs const& args);
    void UpdatePageOverlayClip(PageElementParts const& parts,
        std::optional<urpdf::PageCoordinateMapping> const& mapping = std::nullopt);
    void ClearPageOverlay(PageElementParts const& parts, PageOverlayElement* entry = nullptr);
    void ClearPageElement(PageElementParts const& parts, PageOverlayElement* entry = nullptr);
    void ApplyPageImageSelectionStyle(controls::Canvas const& canvas, bool useWindowsAccentColor);
    void DrawPageImageAreas(controls::Canvas const& canvas, urpdf::PageCoordinateMapping const& mapping,
        PdfDocumentSession const& session, int32_t pageIndex, bool useWindowsAccentColor);
    void DrawPageSearchMatches(controls::Canvas const& canvas, urpdf::PageCoordinateMapping const& mapping,
        PdfDocumentSession const& session, int32_t pageIndex);
    xaml::Style PageSelectionStyle(bool useWindowsAccentColor);
    void ApplyPageSelectionStyle(controls::Canvas const& canvas, bool useWindowsAccentColor);
    void DrawPageSelection(controls::Canvas const& canvas, urpdf::PageCoordinateMapping const& mapping,
        PdfDocumentSession const& session, int32_t pageIndex, bool useWindowsAccentColor);
    winrt::fire_and_forget LaunchExternalUriAsync(std::string utf8Uri);
}
