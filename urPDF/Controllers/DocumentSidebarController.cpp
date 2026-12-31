#include "pch.h"
#include "Controllers/DocumentSidebarController.h"
#include "Controllers/DocumentViewportController.h"
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PdfPageRasterizer.h"
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <chrono>
#include <cmath>

namespace winrt::urPDF::implementation
{
    namespace automation = winrt::Microsoft::UI::Xaml::Automation;

    DocumentSidebarController::DocumentSidebarController(DocumentViewportController& viewport,
        controls::SplitView split, controls::Primitives::ToggleButton toggle, controls::ListBox tabs,
        controls::ListView pages, controls::TreeView tree, controls::TextBlock status)
        : m_viewport(viewport), m_split(split), m_toggle(toggle), m_tabs(tabs),
          m_pages(pages), m_tree(tree), m_status(status)
    {
        std::weak_ptr<bool> alive = m_alive;
        auto updateToggle = [](foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
        {
            auto button = sender.as<controls::Primitives::ToggleButton>();
            const bool open = button.IsChecked().Value();
            button.Content().as<controls::FontIcon>().Glyph(open ? L"\uEA49" : L"\uEA5B");
            const hstring tooltip = open ? L"Hide sidebar" : L"Show sidebar";
            controls::ToolTipService::SetToolTip(button, box_value(tooltip));
        };
        toggle.Checked(updateToggle);
        toggle.Unchecked(updateToggle);
        toggle.Click([this, alive](auto const&, auto const&)
        {
            if (alive.expired()) { return; }
            m_open = m_toggle.IsChecked().Value();
            UpdatePane();
        });
        split.SizeChanged([this, alive](auto const&, auto const&)
        {
            if (!alive.expired()) { UpdatePane(); }
        });
        split.PaneClosed([this, alive](auto const&, auto const&)
        {
            if (alive.expired() || m_split.IsPaneOpen() || !m_toggle.IsEnabled()) { return; }
            m_open = false;
            m_toggle.IsChecked(false);
            Refresh();
        });
        tabs.SelectionChanged([this, alive](auto const&, auto const&)
        {
            if (alive.expired()) { return; }
            Refresh();
            if (!m_split.IsPaneOpen()) { return; }

            BOOL enabled = TRUE;
            if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && !enabled) { return; }

            // Fade only on tab changes, independent of when individual rows arrive.
            namespace animation = xaml::Media::Animation;
            animation::Storyboard transition;
            auto fade = [&](xaml::UIElement const& target)
            {
                animation::DoubleAnimation opacity;
                opacity.From(0.0);
                opacity.To(1.0);
                opacity.Duration(xaml::DurationHelper::FromTimeSpan(std::chrono::milliseconds(120)));
                opacity.FillBehavior(animation::FillBehavior::Stop);
                animation::Storyboard::SetTarget(opacity, target);
                animation::Storyboard::SetTargetProperty(opacity, L"Opacity");
                transition.Children().Append(opacity);
            };
            if (m_tabs.SelectedIndex() == 0) { fade(m_pages); }
            else { fade(m_tree); fade(m_status); }
            transition.Begin();
        });
        pages.ItemClick([this, alive](auto const&, controls::ItemClickEventArgs const& args)
        {
            if (!alive.expired()) { Navigate(unbox_value<int>(args.ClickedItem())); }
        });
        pages.ContainerContentChanging([this, alive](auto const&, controls::ContainerContentChangingEventArgs const& args)
        {
            if (alive.expired()) { return; }
            auto panel = args.ItemContainer().ContentTemplateRoot().try_as<controls::StackPanel>();
            if (!panel) { return; }
            auto preview = panel.Children().GetAt(0).as<controls::Grid>();
            auto image = preview.Children().GetAt(0).as<controls::Image>();
            auto frame = preview.Children().GetAt(1);
            frame.Opacity(0);
            std::erase_if(m_frames, [&](auto const& entry) { return entry.second == frame; });
            image.Source(nullptr);
            std::erase_if(m_waiting, [&](auto const& entry) { return entry.second == image; });
            auto session = m_session.lock();
            if (args.InRecycleQueue() || !session || !m_cancel) { return; }
            const int index = args.ItemIndex();
            if (index < 0 || index >= session->m_pagecount) { return; }
            m_frames.insert_or_assign(index, frame);
            frame.Opacity(index == m_page - 1 ? 1 : 0);
            automation::AutomationProperties::SetName(args.ItemContainer(), L"Page " + to_hstring(index + 1));
            if (auto cached = m_cache.Get({ session->m_documentId, index, m_rotation }))
            {
                image.Source(*cached);
                return;
            }
            m_waiting.insert_or_assign(index, image);
            PumpThumbnails();
        });
        tree.ItemInvoked([this, alive](auto const&, controls::TreeViewItemInvokedEventArgs const& args)
        {
            if (alive.expired() || !m_outline) { return; }
            auto node = args.InvokedItem().try_as<controls::TreeViewNode>();
            if (!node) { return; }
            const auto index = unbox_value<uint32_t>(node.Content().as<controls::Grid>().Tag());
            const auto& entry = m_outline->at(index);
            if (!entry.pageNumber) { node.IsExpanded(!node.IsExpanded()); return; }
            auto session = m_session.lock();
            if (!session) { return; }
            const auto b = session->m_pageBounds[entry.pageNumber - 1];
            auto fraction = [](float value, float start, float end)
            {
                return std::isfinite(value) && end > start ? std::clamp((value - start) / (end - start), 0.f, 1.f) : 0.f;
            };
            const auto x = fraction(entry.x, b.x0, b.x1);
            const auto y = fraction(entry.y, b.y0, b.y1);
            switch (m_rotation)
            {
            case 90: Navigate(entry.pageNumber, 1 - y, x); break;
            case 180: Navigate(entry.pageNumber, 1 - x, 1 - y); break;
            case 270: Navigate(entry.pageNumber, y, 1 - x); break;
            default: Navigate(entry.pageNumber, x, y); break;
            }
        });
    }

    DocumentSidebarController::~DocumentSidebarController()
    {
        m_alive.reset();
        Cancel();
    }

    void DocumentSidebarController::Cancel()
    {
        if (m_cancel) { m_cancel->store(true); }
        m_cancel.reset();
        m_waiting.clear();
        m_frames.clear();
        m_navigatingFromThumbnail = false;
        m_busy = false;
    }

    void DocumentSidebarController::SetDocument(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (session && m_session.lock() == session) { return; }
        Cancel();
        m_session = session;
        m_page = session ? session->m_currentPageIndex : 0;
        m_rotation = session ? session->m_viewState.rotation : 0;
        m_outline.reset();
        m_nodes.clear();
        m_tree.RootNodes().Clear();
        m_cache.Clear();
        m_toggle.IsEnabled(session && session->m_pagecount > 0);
        const bool wasOpen = m_split.IsPaneOpen();
        UpdatePane();
        if (wasOpen == m_split.IsPaneOpen()) { Refresh(); }
    }

    void DocumentSidebarController::UpdatePane()
    {
        const bool open = m_open && m_toggle.IsEnabled();
        const auto mode = m_split.ActualWidth() < 800 ? controls::SplitViewDisplayMode::Overlay
                                                     : controls::SplitViewDisplayMode::Inline;
        const bool wasInline = m_split.IsPaneOpen() && m_split.DisplayMode() == controls::SplitViewDisplayMode::Inline;
        const bool changed = open != m_split.IsPaneOpen();
        if (wasInline != (open && mode == controls::SplitViewDisplayMode::Inline) && m_toggle.IsEnabled())
        {
            const bool animate = changed && mode == controls::SplitViewDisplayMode::Inline
                && mode == m_split.DisplayMode();
            m_viewport.PrepareSidebarResize(animate ? (open ? -1 : 1) * m_split.OpenPaneLength() : 0);
        }
        m_split.DisplayMode(mode);
        m_toggle.IsChecked(open);
        m_split.IsPaneOpen(open);
        if (changed) { Refresh(); }
    }

    void DocumentSidebarController::SetPage(int page)
    {
        auto session = m_session.lock();
        if (!session) { return; }
        if (m_rotation != session->m_viewState.rotation)
        {
            m_rotation = session->m_viewState.rotation;
            m_page = page;
            Refresh();
        }
        else if (m_page != page)
        {
            m_page = page;
            if (!m_navigatingFromThumbnail) { SelectCurrent(); }
        }
    }

    void DocumentSidebarController::FinishThumbnailNavigation()
    {
        if (!m_navigatingFromThumbnail) { return; }
        SelectCurrent();
        m_navigatingFromThumbnail = false;
    }

    void DocumentSidebarController::Navigate(int page, double x, double y)
    {
        if (m_viewport.IsViewStatePending() || m_viewport.PresentedSession() != m_session.lock()) { return; }
        // Keep the clicked row in place while the document animates through intermediate pages.
        m_navigatingFromThumbnail = m_pages.Visibility() == xaml::Visibility::Visible && page != m_page;
        m_viewport.ScrollToPage(page, x, y);
        if (m_split.DisplayMode() == controls::SplitViewDisplayMode::Overlay)
        {
            m_open = false;
            UpdatePane();
        }
    }

    void DocumentSidebarController::Refresh()
    {
        Cancel();
        m_pages.ItemsSource(nullptr);
        auto session = m_session.lock();
        if (!m_split.IsPaneOpen() || !session) { return; }

        m_cancel = std::make_shared<std::atomic<bool>>(false);
        const bool pages = m_tabs.SelectedIndex() == 0;
        m_pages.Visibility(pages ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        m_tree.Visibility(pages ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
        m_status.Visibility(xaml::Visibility::Collapsed);
        if (pages)
        {
            std::vector<foundation::IInspectable> items;
            items.reserve(session->m_pagecount);
            for (int page = 1; page <= session->m_pagecount; ++page) { items.push_back(box_value(page)); }
            m_pages.ItemsSource(single_threaded_observable_vector<foundation::IInspectable>(std::move(items)));
        }
        else if (!m_outline) { LoadOutline(); }
        else if (m_outline->empty()) { m_status.Visibility(xaml::Visibility::Visible); }
        SelectCurrent();
    }

    void DocumentSidebarController::SelectCurrent()
    {
        if (!m_split.IsPaneOpen() || m_page < 1) { return; }
        if (m_pages.Visibility() == xaml::Visibility::Visible)
        {
            if (static_cast<uint32_t>(m_page) > m_pages.Items().Size()) { return; }
            for (auto const& [index, frame] : m_frames)
            {
                frame.Opacity(index == m_page - 1 ? 1 : 0);
            }
            m_pages.SelectedIndex(m_page - 1);
            if (!m_navigatingFromThumbnail) { m_pages.ScrollIntoView(m_pages.SelectedItem()); }
        }
        else if (m_outline)
        {
            controls::TreeViewNode current{ nullptr };
            int best = 0;
            for (size_t i = 0; i < m_nodes.size(); ++i)
            {
                const auto page = (*m_outline)[i].pageNumber;
                if (page > best && page <= m_page) { current = m_nodes[i]; best = page; }
            }
            m_tree.SelectedNode(current);
        }
    }

    void DocumentSidebarController::LoadOutline()
    {
        auto session = m_session.lock();
        if (!session) { return; }
        m_status.Text(L"Loading outline...");
        m_status.Visibility(xaml::Visibility::Visible);
        QueueMuPdfWork(session->m_runtime->Work().TryRegister(),
            [session, cancel = m_cancel]
            {
                auto context = session->m_runtime->CloneContext();
                std::lock_guard lock(session->m_documentMutex);
                if (cancel->load()) { return std::vector<urpdf::OutlineEntry>{}; }
                return urpdf::CollectOutline(context.get(), session->m_doc, session->m_pagecount);
            },
            [this, cancel = m_cancel, dispatcher = m_split.DispatcherQueue()](auto entries, std::exception_ptr)
            {
                TryPublishResult(dispatcher, cancel, [this, cancel, entries = std::move(entries)]() mutable
                {
                    if (cancel->load()) { return; }
                    if (!entries) { m_status.Text(L"Could not load the outline."); return; }
                    m_outline = std::move(entries);
                    ShowOutline();
                });
            });
    }

    void DocumentSidebarController::ShowOutline()
    {
        if (m_outline->empty())
        {
            m_status.Text(L"This document has no outline.");
            return;
        }
        m_status.Visibility(xaml::Visibility::Collapsed);
        std::vector<controls::TreeViewNode> parents;
        for (auto const& entry : *m_outline)
        {
            controls::TreeViewNode node;
            controls::Grid row;
            row.Tag(box_value(static_cast<uint32_t>(m_nodes.size())));
            controls::ColumnDefinition titleColumn, numberColumn;
            numberColumn.Width({ 40, xaml::GridUnitType::Pixel });
            row.ColumnDefinitions().Append(titleColumn);
            row.ColumnDefinitions().Append(numberColumn);
            controls::TextBlock title;
            title.Text(to_hstring(entry.title));
            title.TextTrimming(xaml::TextTrimming::CharacterEllipsis);
            controls::ToolTipService::SetToolTip(title, box_value(title.Text()));
            row.Children().Append(title);
            if (entry.pageNumber)
            {
                controls::TextBlock number;
                number.Text(to_hstring(entry.pageNumber));
                number.Opacity(0.65);
                number.HorizontalAlignment(xaml::HorizontalAlignment::Right);
                controls::Grid::SetColumn(number, 1);
                row.Children().Append(number);
            }
            node.Content(row);
            parents.resize(entry.depth, nullptr);
            if (parents.empty()) { m_tree.RootNodes().Append(node); }
            else { parents.back().Children().Append(node); }
            parents.push_back(node);
            m_nodes.push_back(node);
        }
        for (size_t i = 0; i < m_nodes.size(); ++i)
        {
            m_nodes[i].IsExpanded((*m_outline)[i].expanded);
        }
        SelectCurrent();
    }

    void DocumentSidebarController::PumpThumbnails()
    {
        // Only one small raster at a time competes for the document lock.
        auto session = m_session.lock();
        if (m_busy || !session || m_waiting.empty() || !m_cancel) { return; }
        auto next = m_waiting.find(m_page - 1);
        if (next == m_waiting.end()) { next = m_waiting.begin(); }
        const int index = next->first;
        const auto bounds = session->m_pageBounds.at(index);
        const urpdf::PageBitmapCacheKey key{ session->m_documentId, index, m_rotation };
        m_busy = true;
        QueueMuPdfWork(session->m_runtime->Work().TryRegister(),
            [session, key, bounds, cancel = m_cancel]() -> std::optional<SoftwarePageBitmap>
            {
                const double size = (std::max)(bounds.x1 - bounds.x0, bounds.y1 - bounds.y0);
                if (!(size > 0) || cancel->load()) { return {}; }
                const int scale = LimitedPageRenderScaleBucket(bounds, key.rotation, 440.0 / size);
                auto context = session->m_runtime->CloneContext();
                std::lock_guard lock(session->m_documentMutex);
                if (cancel->load()) { return {}; }
                return RenderPageToSoftwareBitmap(context.get(), session->m_doc,
                    key.pageIndex, bounds, scale, key.rotation);
            },
            [this, key, cancel = m_cancel, dispatcher = m_split.DispatcherQueue()](auto result, std::exception_ptr)
            {
                TryPublishResult(dispatcher, cancel, [this, key, cancel, result = std::move(result)]
                {
                    if (cancel->load()) { return; }
                    m_busy = false;
                    auto waiting = m_waiting.extract(key.pageIndex);
                    if (!waiting.empty() && result && *result)
                    {
                        auto const& bitmap = (**result).source;
                        imaging::WriteableBitmap source(bitmap.PixelWidth(), bitmap.PixelHeight());
                        bitmap.CopyToBuffer(source.PixelBuffer());
                        waiting.mapped().Source(source);
                        m_cache.Store(key, source, source.PixelBuffer().Capacity());
                    }
                    PumpThumbnails();
                });
            });
    }
}
