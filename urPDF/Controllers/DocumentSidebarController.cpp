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
#include <limits>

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
        m_toggleChecked = toggle.Checked(auto_revoke, updateToggle);
        m_toggleUnchecked = toggle.Unchecked(auto_revoke, updateToggle);
        m_toggleClick = toggle.Click(auto_revoke, [this, alive](auto const&, auto const&)
        {
            if (alive.expired()) { return; }
            m_open = m_toggle.IsChecked().Value();
            UpdatePane();
        });
        m_splitSizeChanged = split.SizeChanged(auto_revoke, [this, alive](auto const&, auto const&)
        {
            if (!alive.expired()) { UpdatePane(); }
        });
        m_splitPaneClosed = split.PaneClosed(auto_revoke, [this, alive](auto const&, auto const&)
        {
            if (alive.expired() || m_split.IsPaneOpen() || m_fullscreen || !m_hasDocument) { return; }
            m_open = false;
            m_toggle.IsChecked(false);
            Refresh();
        });
        m_tabsSelectionChanged = tabs.SelectionChanged(auto_revoke, [this, alive](auto const&, auto const&)
        {
            if (alive.expired()) { return; }
            const int index = m_tabs.SelectedIndex();
            if (index < 0) { m_tabs.SelectedIndex(m_selectedTab); return; }
            if (index == m_selectedTab) { return; }
            m_selectedTab = index;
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
        m_pagesItemClick = pages.ItemClick(auto_revoke, [this, alive](auto const&, controls::ItemClickEventArgs const& args)
        {
            if (!alive.expired()) { Navigate(unbox_value<int>(args.ClickedItem())); }
        });
        m_pagesContainerContentChanging = pages.ContainerContentChanging(auto_revoke, [this, alive](auto const&, controls::ContainerContentChangingEventArgs const& args)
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
            auto bounds = session->m_pageBounds[index];
            double width = bounds.x1 - bounds.x0;
            double height = bounds.y1 - bounds.y0;
            if (m_rotation == 90 || m_rotation == 270) { std::swap(width, height); }
            if (!(width > 0 && height > 0) || !std::isfinite(width) || !std::isfinite(height)) { return; }
            const double scale = (std::min)(196.0 / width, 220.0 / height);
            preview.Width(width * scale);
            preview.Height(height * scale);
            m_frames.insert_or_assign(index, frame);
            frame.Opacity(index == m_page - 1 ? 1 : 0);
            automation::AutomationProperties::SetName(args.ItemContainer(), L"Page " + to_hstring(index + 1));
            if (auto cached = m_cache.Get({ session->m_documentId, index, m_rotation }))
            {
                image.Source(*cached);
                return;
            }
            m_waiting.insert_or_assign(index, image);
            if (m_waiting.size() == 1 && !m_busy)
            {
                m_split.DispatcherQueue().TryEnqueue(dispatching::DispatcherQueuePriority::Low, [this, alive]
                {
                    if (!alive.expired()) { PumpThumbnails(); }
                });
            }
        });
        m_treeItemInvoked = tree.ItemInvoked(auto_revoke, [this, alive](auto const&, controls::TreeViewItemInvokedEventArgs const& args)
        {
            if (alive.expired() || !m_outline) { return; }
            auto node = args.InvokedItem().try_as<controls::TreeViewNode>();
            if (!node) { return; }
            auto row = node.Content().as<foundation::Collections::IVector<foundation::IInspectable>>();
            const auto index = unbox_value<uint32_t>(row.GetAt(2));
            if (index >= m_nodes.size() || m_nodes[index] != node) { return; }
            const auto& entry = m_outline->at(index);
            if (!entry.pageNumber) { node.IsExpanded(!node.IsExpanded()); return; }
            Navigate(entry.pageNumber, index);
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
        m_navigating = false;
        m_busy = false;
    }

    void DocumentSidebarController::SetDocument(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (session && m_session.lock() == session) { return; }
        Cancel();
        m_pendingNavigation.reset();
        m_tree.SelectedNode(nullptr);
        m_tree.RootNodes().Clear();
        if (auto previous = m_session.lock())
        {
            if (auto it = m_savedNodes.find(previous->m_documentId); it != m_savedNodes.end())
            {
                it->second = std::move(m_nodes);
            }
        }
        m_nodes.clear();
        m_session = session;
        m_page = session ? session->m_currentPageIndex : 0;
        m_rotation = session ? session->m_viewState.rotation : 0;
        m_outline = session ? session->m_outline : nullptr;
        m_selectedEntry.reset();
        m_pages.ItemsSource(nullptr);
        m_hasDocument = session && session->m_pagecount > 0;
        m_toggle.IsEnabled(m_hasDocument);
        const bool wasOpen = m_split.IsPaneOpen();
        UpdatePane();
        if (wasOpen == m_split.IsPaneOpen()) { Refresh(); }
    }

    void DocumentSidebarController::ClearDocumentCache(std::uint64_t id)
    {
        m_cache.ClearDocument(id);
        m_savedNodes.erase(id);
    }

    void DocumentSidebarController::SetFullscreen(bool active)
    {
        if (m_fullscreen == active) { return; }
        m_fullscreen = active;
        // Keep the same list and tree instances, including their scroll offsets.
        if (active && m_cancel && m_selectedTab == 0)
        {
            m_cancel->store(true);
            m_cancel = std::make_shared<std::atomic<bool>>(false);
            m_busy = false;
        }
        UpdatePane(false);
        if (!active)
        {
            SelectCurrent(false);
            PumpThumbnails();
        }
    }

    void DocumentSidebarController::UpdatePane(bool allowAnimation)
    {
        const bool open = m_open && !m_fullscreen && m_hasDocument;
        const auto mode = m_split.ActualWidth() < 800 ? controls::SplitViewDisplayMode::Overlay
                                                     : controls::SplitViewDisplayMode::Inline;
        const bool wasInline = m_split.IsPaneOpen() && m_split.DisplayMode() == controls::SplitViewDisplayMode::Inline;
        const bool changed = open != m_split.IsPaneOpen();
        if (wasInline != (open && mode == controls::SplitViewDisplayMode::Inline) && m_hasDocument)
        {
            const bool animate = allowAnimation && changed && mode == controls::SplitViewDisplayMode::Inline
                && mode == m_split.DisplayMode();
            m_viewport.PrepareSidebarResize(animate ? (open ? -1 : 1) * m_split.OpenPaneLength() : 0);
        }
        m_split.DisplayMode(mode);
        m_toggle.IsChecked(open);
        m_split.IsPaneOpen(open);
        if (changed && open && !m_cancel) { Refresh(); }
        // Keep the rows visible during the closing slide. PaneClosed releases them.
        if (changed && !open && !m_fullscreen) { Cancel(); }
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
            if (!m_navigating && !m_pendingNavigation) { SelectCurrent(); }
        }
    }

    void DocumentSidebarController::FinishNavigation()
    {
        if (!m_navigating) { return; }
        m_navigating = false;
        SelectCurrent(false);
    }

    void DocumentSidebarController::ResumeNavigation()
    {
        if (!m_pendingNavigation) { return; }
        const auto target = *m_pendingNavigation;
        Navigate(target.page, target.entry);
    }

    void DocumentSidebarController::Navigate(int page, std::optional<size_t> index)
    {
        auto session = m_session.lock();
        if (!session) { return; }
        if (m_viewport.IsViewStatePending() || m_viewport.PresentedSession() != session)
        {
            // Resolve the most recent click against the final layout and rotation.
            m_pendingNavigation = Destination{ page, index };
            return;
        }
        m_pendingNavigation.reset();
        double x = -1, y = 0;
        if (index)
        {
            const auto& entry = m_outline->at(*index);
            const auto b = session->m_pageBounds[page - 1];
            const auto target = urpdf::OutlinePosition((entry.x - b.x0) / (b.x1 - b.x0),
                (entry.y - b.y0) / (b.y1 - b.y0), session->m_viewState.rotation);
            x = target.x;
            y = target.y;
        }
        m_selectedEntry = index;
        m_navigating = true;
        if (!m_viewport.ScrollToPage(page, x, y))
        {
            // A same-row jump has no final ViewChanged. Wait for the control
            // to commit its own selection before reconciling the clicked row.
            m_navigating = false;
            m_pages.DispatcherQueue().TryEnqueue([this, alive = std::weak_ptr(m_alive)]
            {
                if (!alive.expired() && !m_navigating && !m_pendingNavigation) { SelectCurrent(false); }
            });
        }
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
        else if (m_nodes.empty()) { ShowOutline(); return; }
        SelectCurrent();
    }

    void DocumentSidebarController::SelectCurrent(bool scroll)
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
            if (scroll && !m_pendingNavigation) { m_pages.ScrollIntoView(m_pages.SelectedItem()); }
        }
        else if (m_outline)
        {
            if (m_selectedEntry && *m_selectedEntry < m_nodes.size())
            {
                const int target = (*m_outline)[*m_selectedEntry].pageNumber;
                auto session = m_session.lock();
                if (target == m_page || (session && session->m_viewState.bookView &&
                    (target - 1) / 2 == (m_page - 1) / 2) || m_viewport.IsPageVisible(target))
                {
                    m_tree.SelectedNode(m_nodes[*m_selectedEntry]);
                    return;
                }
                m_selectedEntry.reset();
            }
            controls::TreeViewNode current{ nullptr };
            int best = 0;
            for (size_t i = 0; i < m_nodes.size(); ++i)
            {
                const auto page = (*m_outline)[i].pageNumber;
                if (page <= 0 || page > m_page || page < best) { continue; }
                if (page > best)
                {
                    current = m_nodes[i];
                    best = page;
                }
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
        auto registration = session->m_runtime->Work().TryRegister();
        if (!registration) { return; }
        QueueMuPdfWork(std::move(registration),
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
                    auto session = m_session.lock();
                    if (!session) { return; }
                    m_outline = session->m_outline = std::make_shared<std::vector<urpdf::OutlineEntry>>(std::move(*entries));
                    ShowOutline();
                });
            });
    }

    void DocumentSidebarController::ShowOutline()
    {
        if (m_outline->empty())
        {
            m_status.Visibility(xaml::Visibility::Visible);
            m_status.Text(L"This document has no outline.");
            return;
        }
        m_status.Visibility(xaml::Visibility::Collapsed);
        auto session = m_session.lock();
        if (!session) { return; }
        auto& saved = m_savedNodes[session->m_documentId];
        if (!saved.empty())
        {
            m_nodes.swap(saved);
            for (size_t i = 0; i < m_nodes.size(); ++i)
            {
                if (!(*m_outline)[i].depth) { m_tree.RootNodes().Append(m_nodes[i]); }
            }
            SelectCurrent();
            return;
        }
        std::vector<controls::TreeViewNode> parents;
        for (auto const& entry : *m_outline)
        {
            controls::TreeViewNode node;
            // Store only data. TreeView creates visuals for realized nodes in its template.
            node.Content(single_threaded_vector<foundation::IInspectable>({
                box_value(to_hstring(entry.title)),
                box_value(entry.pageNumber ? to_hstring(entry.pageNumber) : hstring{}),
                box_value(static_cast<uint32_t>(m_nodes.size())) }));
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
        if (m_fullscreen || m_busy || !session || m_waiting.empty() || !m_cancel) { return; }
        // Prefer visible rows over the ListView virtualization buffer.
        auto next = m_waiting.begin();
        double nearest = (std::numeric_limits<double>::max)();
        for (auto it = m_waiting.begin(); it != m_waiting.end(); ++it)
        {
            auto image = it->second;
            if (!image.IsLoaded()) { continue; }
            const auto y = image.TransformToVisual(m_pages).TransformPoint({ 0, 0 }).Y;
            const double distance = std::abs(y + image.ActualHeight() / 2 - m_pages.ActualHeight() / 2);
            if (distance < nearest) { next = it; nearest = distance; }
        }
        const int index = next->first;
        const auto bounds = session->m_pageBounds.at(index);
        const urpdf::PageBitmapCacheKey key{ session->m_documentId, index, m_rotation };
        auto registration = session->m_runtime->Work().TryRegister();
        if (!registration) { return; }
        m_busy = true;
        QueueMuPdfWork(std::move(registration),
            [session, key, bounds, cancel = m_cancel]
            {
                return RenderThumbnail(*session, key.pageIndex, bounds, key.rotation, *cancel);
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
                        auto const& bitmap = *result;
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
