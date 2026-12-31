#include "pch.h"

// Corresponding
#include "Controllers/TabController.h"

// Project
#include "Controllers/DefaultViewerPromptController.h"
#include "Controllers/DocumentOpenController.h"
#include "Controllers/DocumentSearchController.h"
#include "Controllers/DocumentViewportController.h"
#include "Controllers/WindowFullscreenController.h"
#include "Rendering/PageOverlayController.h"
#include "Rendering/PageRenderController.h"
#include "Controllers/PageSelectionController.h"
#include "Settings/WindowPlacement.h"

// Standard C++
#include <algorithm>
#include <utility>

// Windows SDK / WinRT
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace controls   = winrt::Microsoft::UI::Xaml::Controls;
namespace foundation = winrt::Windows::Foundation;
namespace media      = winrt::Microsoft::UI::Xaml::Media;
namespace xaml       = winrt::Microsoft::UI::Xaml;

namespace
{
    constexpr wchar_t TabDragProperty[] = L"urPDF.Tab";

    struct TabDragKeyboardState
    {
        HHOOK hook{};
        bool cancelled{};
        controls::TabViewItem tab{ nullptr };
        winrt::urPDF::implementation::TabController const* owner{ nullptr };
        void Stop() noexcept
        {
            if (hook) { UnhookWindowsHookEx(std::exchange(hook, nullptr)); }
        }
        void Reset(bool clearCancelled = true) noexcept
        {
            Stop();
            if (clearCancelled) { cancelled = false; }
            tab = nullptr;
            owner = nullptr;
        }
        ~TabDragKeyboardState() { Stop(); }
    };
    thread_local TabDragKeyboardState TabDragKeyboard;

    LRESULT CALLBACK TrackTabDragKey(int code, WPARAM key, LPARAM state)
    {
        if (code >= 0 && key == VK_ESCAPE && !(state & 0x80000000)) { TabDragKeyboard.cancelled = true; }
        return CallNextHookEx(nullptr, code, key, state);
    }

    struct EmptyTabContent : winrt::implements<EmptyTabContent, foundation::IStringable>
    {
        winrt::hstring ToString() const { return {}; }
    };

    controls::TabViewItem DraggedTab(xaml::DragEventArgs const& args)
    {
        auto properties = args.DataView().Properties();
        return properties.HasKey(TabDragProperty) ? TabDragKeyboard.tab : nullptr;
    }

    bool IsTabListDrag(xaml::DragEventArgs const& args)
    {
        auto element = args.OriginalSource().try_as<xaml::DependencyObject>();
        while (element)
        {
            if (element.try_as<controls::Primitives::TabViewListView>()) { return true; }
            element = media::VisualTreeHelper::GetParent(element);
        }
        return false;
    }
}

namespace winrt::urPDF::implementation
{
    bool TabController::IsTabDragging() noexcept
    {
        return TabDragKeyboard.tab != nullptr;
    }

    controls::TabViewItem TabController::CreateTabItem()
    {
        controls::TabViewItem tab;
        tab.Content(winrt::make<EmptyTabContent>());
        return tab;
    }

    TabController::TabController(Host host)
        : m_host(std::move(host)),
          m_createInitialEmptyTab(m_host.createInitialEmptyTab)
    {
    }

    TabController::~TabController()
    {
        Shutdown();
    }

    bool TabController::IsClosed() const
    {
        return m_host.isClosed && m_host.isClosed();
    }

    bool TabController::IsBusyOpening() const
    {
        return m_host.openController && m_host.openController->IsBusyOpening();
    }

    void TabController::Shutdown() noexcept
    {
        if (TabDragKeyboard.owner == this)
        {
            TabDragKeyboard.Reset();
        }
        for (auto const& tabEntry : m_openedTabs)
        {
            tabEntry.second->CancelWork();
        }
        m_openedTabs.clear();
        m_host.fullscreenController = nullptr;
        m_host.defaultViewerPromptController = nullptr;
        m_host.overlayController = nullptr;
        m_host.renderController = nullptr;
        m_host.searchController = nullptr;
        m_host.selectionController = nullptr;
        m_host.viewportController = nullptr;
        m_host.openController = nullptr;
        m_host.runtime.reset();
    }

    bool TabController::IsTabViewLoaded() const noexcept
    {
        return m_isTabViewLoaded;
    }

    std::shared_ptr<PdfDocumentSession> TabController::SelectedSession() const
    {
        if (IsClosed() || !m_host.mainTabView) { return nullptr; }
        const auto tab = m_host.mainTabView.SelectedItem().try_as<controls::TabViewItem>();
        const auto found = m_openedTabs.find(tab);
        return found != m_openedTabs.end() ? found->second : nullptr;
    }

    bool TabController::OwnsDocument(std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId) const noexcept
    {
        return session && documentId != 0 && session->m_documentId == documentId
            && std::any_of(m_openedTabs.begin(), m_openedTabs.end(),
                [&](auto const& tab) { return tab.second == session; });
    }

    bool TabController::HasOpenedTab(controls::TabViewItem const& tab) const
    {
        return m_openedTabs.contains(tab);
    }

    void TabController::ForEachOpenedSession(std::function<void(std::shared_ptr<PdfDocumentSession> const&)> const& callback) const
    {
        if (!callback) { return; }
        for (auto const& [tab, session] : m_openedTabs)
        {
            if (session) { callback(session); }
        }
    }

    void TabController::PresentOpenedSession(std::shared_ptr<PdfDocumentSession> const& session,
        std::optional<winrt::weak_ref<controls::TabViewItem>> const& requestedTarget,
        controls::TabViewItem& outLoadingTabItem)
    {
        auto tabView = m_host.mainTabView;
        const auto previous = m_openedTabs.find(tabView.SelectedItem().try_as<controls::TabViewItem>());
        if (previous != m_openedTabs.end() && m_host.selectionController)
        {
            m_host.selectionController->ClearPageTextSelection(previous->second);
            m_host.selectionController->ClearPageImageSelection(previous->second);
        }

        auto targetTab = requestedTarget
            ? requestedTarget->get()
            : tabView.SelectedItem().try_as<controls::TabViewItem>();
        uint32_t targetIndex;
        if (targetTab && (m_openedTabs.contains(targetTab) || !tabView.TabItems().IndexOf(targetTab, targetIndex)))
        {
            targetTab = nullptr;
        }
        const bool append = !targetTab;
        if (targetTab)
        {
            targetTab.Content(nullptr);
        }
        else
        {
            targetTab = CreateTabItem();
        }
        outLoadingTabItem = targetTab;
        if (m_host.viewportController) { m_host.viewportController->SavePresentedViewState(); }
        targetTab.Header(winrt::box_value(session->m_fileName));
        controls::SymbolIconSource tabIcon;
        tabIcon.Symbol(controls::Symbol::Document);
        targetTab.IconSource(tabIcon);
        m_openedTabs[targetTab] = session;
        // Appending the first tab can synchronously select it.
        if (append)
        {
            try { tabView.TabItems().Append(targetTab); }
            catch (...)
            {
                m_openedTabs.erase(targetTab);
                throw;
            }
            if (tabView.SelectedItem() == targetTab) { return; }
        }
        if (tabView.SelectedItem() != targetTab)
        {
            tabView.SelectedItem(targetTab);
            return;
        }
        if (m_host.viewportController) { m_host.viewportController->RestoreViewState(session); }
        if (m_host.syncSearchBarToDocument) { m_host.syncSearchBarToDocument(session); }
    }

    void TabController::CloseFailedOpeningTab(controls::TabViewItem const& tab)
    {
        if (!tab) { return; }
        if (m_host.mainTabView.TabItems().Size() == 1) { HandleAddButtonClick(); }
        CloseTab(tab);
    }

    void TabController::HandleTabViewLoaded(controls::TabView const& tabView)
    {
        if (m_createInitialEmptyTab && tabView.TabItems().Size() == 0)
        {
            HandleAddButtonClick();
        }

        if (m_host.fullscreenController)
        {
            m_host.fullscreenController->AttachMoveSizeObserver();
        }

        m_isTabViewLoaded = true;
        if (m_host.openController) { m_host.openController->ProcessPendingOpens(); }
        if (m_host.defaultViewerPromptController) { m_host.defaultViewerPromptController->SchedulePrompt(); }
    }

    void TabController::HandleAddButtonClick()
    {
        auto tabView = m_host.mainTabView;
        auto newTab = CreateTabItem();

        newTab.Header(winrt::box_value(L"New tab"));
        controls::SymbolIconSource tabIcon;
        tabIcon.Symbol(controls::Symbol::Document);
        newTab.IconSource(tabIcon);

        tabView.TabItems().Append(newTab);
        tabView.SelectedItem(newTab);
    }

    void TabController::HandleSelectionChanged(controls::TabView const& tabView, controls::SelectionChangedEventArgs const& args)
    {
        for (auto const& removedItem : args.RemovedItems())
        {
            auto removedTab = removedItem.try_as<controls::TabViewItem>();
            auto removedEntry = m_openedTabs.find(removedTab);
            if (removedEntry != m_openedTabs.end())
            {
                if (m_host.viewportController) { m_host.viewportController->SaveViewState(removedEntry->second); }
                if (m_host.selectionController) { m_host.selectionController->CancelSelectionCopy(removedEntry->second); }
                if (m_host.searchController) { m_host.searchController->CancelPendingSearchDebounce(removedEntry->second); }
            }
        }
        if (m_host.overlayController) { m_host.overlayController->ClearPageOverlays(); }
        if (m_host.renderController)
        {
            m_host.renderController->DetachRenderView();
            m_host.renderController->CancelPendingZoomRender();
        }
        auto currentTab = tabView.SelectedItem().try_as<controls::TabViewItem>();
        auto currentEntry = m_openedTabs.find(currentTab);
        auto session = currentEntry != m_openedTabs.end() ? currentEntry->second : nullptr;

        for (auto const& removedItem : args.RemovedItems())
        {
            auto removedTab = removedItem.try_as<controls::TabViewItem>();
            if (!removedTab) { continue; }

            auto removedEntry = m_openedTabs.find(removedTab);
            if (removedEntry != m_openedTabs.end() && m_host.renderController)
            {
                m_host.renderController->ReleaseSlotsOutsideRange(removedEntry->second);
            }
        }
        if (session)
        {
            if (m_host.viewportController) { m_host.viewportController->RestoreViewState(session); }
            if (m_host.syncSearchBarToDocument) { m_host.syncSearchBarToDocument(session); }
            return;
        }

        m_host.emptyTabDropZone.Visibility(currentTab ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        if (m_host.syncSearchBarToDocument) { m_host.syncSearchBarToDocument(nullptr); }
        if (!IsClosed() && tabView.TabItems().Size() > 0 && m_host.fullscreenController && m_host.fullscreenController->IsFullscreen())
        {
            m_host.fullscreenController->ExitFullscreen();
        }
        if (m_host.viewportController) { m_host.viewportController->PresentEmptyView(); }
    }

    void TabController::HandleTabCloseRequested(controls::TabViewTabCloseRequestedEventArgs const& args)
    {
        CloseTab(args.Tab());
    }

    bool TabController::CanDetachTab(controls::TabViewItem const& tab)
    {
        return CanTransferTab(tab, false);
    }

    bool TabController::CanTransferTab(controls::TabViewItem const& tab, bool allowViewRestore)
    {
        if (!tab || IsClosed()) { return false; }

        auto tabView = m_host.mainTabView;
        uint32_t index;
        if (!tabView.TabItems().IndexOf(tab, index)) { return false; }
        if (IsBusyOpening()) { return false; }

        auto openedTab = m_openedTabs.find(tab);
        if (openedTab == m_openedTabs.end()) { return true; }
        return m_host.viewportController
            && m_host.viewportController->CanTransferSession(openedTab->second, tabView.SelectedItem() == tab, allowViewRestore);
    }

    std::shared_ptr<PdfDocumentSession> TabController::DetachTab(controls::TabViewItem const& tab)
    {
        return DetachTabForTransfer(tab, false);
    }

    std::shared_ptr<PdfDocumentSession> TabController::DetachTabForTransfer(controls::TabViewItem const& tab, bool allowViewRestore)
    {
        if (!CanTransferTab(tab, allowViewRestore)) { return nullptr; }

        auto openedTab = m_openedTabs.find(tab);
        if (openedTab == m_openedTabs.end()) { return nullptr; }
        auto session = openedTab->second;
        auto tabView = m_host.mainTabView;
        uint32_t index;
        if (!tabView.TabItems().IndexOf(tab, index)) { return nullptr; }

        if (tabView.SelectedItem() == tab && m_host.viewportController)
        {
            m_host.viewportController->SaveViewState(session);
        }

        if (m_host.selectionController)
        {
            m_host.selectionController->ClearPageTextSelection(session);
            m_host.selectionController->ClearPageImageSelection(session);
        }
        if (m_host.searchController) { m_host.searchController->ResetPendingDocumentSearch(session); }
        const auto generation = session->m_renderGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
        for (auto& links : session->m_pageLinks) { links.ResetPending(); }
        for (auto& text : session->m_pageText) { text.ResetPending(); }
        if (m_host.renderController) { m_host.renderController->CancelPendingZoomRenderFor(session); }
        if (m_host.viewportController) { m_host.viewportController->DetachSessionPresentation(session); }

        if (m_host.renderController) { m_host.renderController->ClearDocumentCache(session->m_documentId); }
        if (m_host.clearSidebarCache) { m_host.clearSidebarCache(session->m_documentId); }
        if (m_host.overlayController) { m_host.overlayController->ClearPageOverlays(session->m_documentId); }
        if (m_host.renderController) { m_host.renderController->ReleaseSlotsOutsideRange(session); }
        for (auto& slot : session->m_renderedPages)
        {
            slot = PageSlot{ slot.pdfBounds };
            slot.generation = generation;
        }
        session->m_retainedPageFirst = 0;
        session->m_retainedPageLast = -1;

        m_openedTabs.erase(openedTab);
        tabView.TabItems().RemoveAt(index);
        if (!IsClosed() && tabView.TabItems().Size() > 0 && m_openedTabs.empty()
            && m_host.fullscreenController && m_host.fullscreenController->IsFullscreen())
        {
            m_host.fullscreenController->ExitFullscreen();
        }
        return session;
    }

    bool TabController::DetachEmptyTab(controls::TabViewItem const& tab)
    {
        if (!CanDetachTab(tab) || m_openedTabs.contains(tab)) { return false; }

        auto tabView = m_host.mainTabView;
        uint32_t index;
        if (!tabView.TabItems().IndexOf(tab, index)) { return false; }
        if (tabView.SelectedItem() == tab)
        {
            if (m_host.renderController) { m_host.renderController->CancelPendingZoomRender(); }
            if (m_host.viewportController) { m_host.viewportController->ResetPresentation(); }
        }
        tabView.TabItems().RemoveAt(index);
        return true;
    }

    controls::TabViewItem TabController::AttachTab(std::shared_ptr<PdfDocumentSession> const& session, int32_t index,
        controls::TabViewItem const& transferredTab)
    {
        const bool isOpening = m_host.openController && m_host.openController->IsOpeningDocument();
        if (IsClosed() || isOpening || !session || !session->m_layoutLoaded || !session->m_doc
            || session->m_documentId == 0 || session->m_runtime != m_host.runtime)
        {
            return nullptr;
        }
        if (std::any_of(m_openedTabs.begin(), m_openedTabs.end(),
            [&](auto const& entry) { return entry.second == session; }))
        {
            return nullptr;
        }

        auto tabView = m_host.mainTabView;
        auto items = tabView.TabItems();
        const auto insertionIndex = static_cast<uint32_t>(std::clamp(index, 0, static_cast<int32_t>(items.Size())));

        auto tab = transferredTab ? transferredTab : CreateTabItem();
        uint32_t existingIndex;
        if (items.IndexOf(tab, existingIndex)) { return nullptr; }
        tab.Header(winrt::box_value(session->m_fileName));
        controls::SymbolIconSource icon;
        icon.Symbol(controls::Symbol::Document);
        tab.IconSource(icon);

        if (m_host.viewportController) { m_host.viewportController->SavePresentedViewState(); }
        m_openedTabs.emplace(tab, session);
        try
        {
            items.InsertAt(insertionIndex, tab);
            tabView.SelectedItem(tab);
        }
        catch (...)
        {
            m_openedTabs.erase(tab);
            uint32_t insertedIndex;
            if (items.IndexOf(tab, insertedIndex)) { items.RemoveAt(insertedIndex); }
            throw;
        }
        return tab;
    }

    controls::TabViewItem TabController::AttachEmptyTab(controls::TabViewItem const& tab, int32_t index)
    {
        if (!tab || IsClosed() || IsBusyOpening() || m_openedTabs.contains(tab)
            || (m_host.viewportController && m_host.viewportController->IsBusyWithNonRestoreViewChange()))
        {
            return nullptr;
        }
        auto tabView = m_host.mainTabView;
        auto items = tabView.TabItems();
        uint32_t existingIndex;
        if (items.IndexOf(tab, existingIndex)
            || (m_host.findTabControllerForTab && m_host.findTabControllerForTab(tab) != nullptr))
        {
            return nullptr;
        }
        const auto insertionIndex = static_cast<uint32_t>(std::clamp(index, 0, static_cast<int32_t>(items.Size())));

        if (m_host.viewportController) { m_host.viewportController->SavePresentedViewState(); }
        try
        {
            items.InsertAt(insertionIndex, tab);
            tabView.SelectedItem(tab);
        }
        catch (...)
        {
            uint32_t insertedIndex;
            if (items.IndexOf(tab, insertedIndex)) { items.RemoveAt(insertedIndex); }
            throw;
        }
        return tab;
    }

    bool TabController::CanReceiveTabFrom(TabController& source, controls::TabViewItem const& tab)
    {
        if (&source == this || IsClosed() || IsBusyOpening() || m_host.runtime != source.m_host.runtime
            || (m_host.viewportController && m_host.viewportController->IsBusyWithNonRestoreViewChange())
            || !source.CanTransferTab(tab, true))
        {
            return false;
        }

        const bool sourceMatches = m_host.findTabControllerForTab && m_host.findTabControllerForTab(tab) == &source;
        const bool destinationRegistered = m_host.isWindowRegistered && m_host.isWindowRegistered();
        return sourceMatches && destinationRegistered;
    }

    bool TabController::TransferTabFrom(TabController& source, controls::TabViewItem const& tab, int32_t index)
    {
        if (!CanReceiveTabFrom(source, tab)) { return false; }
        auto sourceTabView = source.m_host.mainTabView;
        uint32_t originalIndex;
        if (!sourceTabView.TabItems().IndexOf(tab, originalIndex)) { return false; }
        auto originalSelection = sourceTabView.SelectedItem();
        const bool isEmptyTab = !source.m_openedTabs.contains(tab);
        std::shared_ptr<PdfDocumentSession> session;
        if (isEmptyTab)
        {
            if (!source.DetachEmptyTab(tab)) { return false; }
        }
        else
        {
            session = source.DetachTabForTransfer(tab, true);
            if (!session) { return false; }
        }

        auto restoreSourceTab = [&]
        {
            if (session) { source.m_openedTabs.emplace(tab, session); }
            try
            {
                sourceTabView.TabItems().InsertAt(originalIndex, tab);
            }
            catch (...)
            {
                if (session) { source.m_openedTabs.erase(tab); }
                throw;
            }
            if (sourceTabView.SelectedItem() != originalSelection)
            {
                if (source.m_host.viewportController) { source.m_host.viewportController->SavePresentedViewState(); }
                sourceTabView.SelectedItem(originalSelection);
            }
        };

        controls::TabViewItem attached{ nullptr };
        try
        {
            if (isEmptyTab)
            {
                auto incoming = CreateTabItem();
                incoming.Header(tab.Header());
                incoming.IconSource(tab.IconSource());
                attached = AttachEmptyTab(incoming, index);
            }
            else { attached = AttachTab(session, index); }
        }
        catch (...)
        {
            restoreSourceTab();
            throw;
        }
        if (!attached)
        {
            restoreSourceTab();
            return false;
        }
        if (sourceTabView.TabItems().Size() == 0)
        {
            const auto sourceWindowId = source.m_host.appWindow.Id();
            if (m_host.fullscreenController && m_host.fullscreenController->IsPresentationPending())
            {
                m_host.fullscreenController->SetSourceWindowToClose(sourceWindowId);
            }
            else if (m_host.requestCloseEmptyWindow)
            {
                m_host.requestCloseEmptyWindow(sourceWindowId);
            }
        }
        if (m_host.bringToFront) { m_host.bringToFront(); }
        return true;
    }

    void TabController::HandleTabDragStarting(controls::TabView const& sender,
        controls::TabViewTabDragStartingEventArgs const& args)
    {
        auto tab = args.Tab();
        auto tabView = m_host.mainTabView;
        uint32_t index;
        // Reordering does not transfer document ownership. View-state transfer
        // checks belong at the drop, after the selection has settled.
        if (sender != tabView || !tab || IsClosed() || IsBusyOpening()
            || !tabView.TabItems().IndexOf(tab, index))
        {
            args.Cancel(true);
            return;
        }

        TabDragKeyboard.Reset();
        TabDragKeyboard.tab = tab;
        TabDragKeyboard.owner = this;
        if (m_host.refreshTabDragRegions) { m_host.refreshTabDragRegions(); }
        TabDragKeyboard.hook = SetWindowsHookExW(WH_KEYBOARD, TrackTabDragKey, nullptr, GetCurrentThreadId());
        args.Data().SetData(TabDragProperty, winrt::box_value(true));
        args.Data().Properties().Insert(TabDragProperty, winrt::box_value(true));
        args.Data().RequestedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move);
        POINT cursor{};
        if (GetCursorPos(&cursor))
        {
            const auto position = m_host.appWindow.Position();
            const auto tabPosition = tab.TransformToVisual(sender).TransformPoint({});
            const auto scale = tab.XamlRoot().RasterizationScale();
            const auto firstTab = sender.TabItems().GetAt(0).as<controls::TabViewItem>();
            const auto firstPosition = firstTab.TransformToVisual(sender).TransformPoint({});
            m_tabDragOffset = { cursor.x - position.X - static_cast<int32_t>((tabPosition.X - firstPosition.X) * scale),
                cursor.y - position.Y };
        }
    }

    void TabController::HandleTabDragCompleted()
    {
        if (TabDragKeyboard.owner == this)
        {
            // Keep cancelled intact until HandleTabDroppedOutside runs immediately after.
            TabDragKeyboard.Reset(false);
        }
        if (m_host.refreshTabDragRegions) { m_host.refreshTabDragRegions(); }
    }

    void TabController::HandleTabStripDragOver(xaml::DragEventArgs const& args)
    {
        auto tab = DraggedTab(args);
        auto* sourceController = m_host.findTabControllerForTab ? m_host.findTabControllerForTab(tab) : nullptr;
        if (!sourceController) { return; }
        if (sourceController == this && IsTabListDrag(args)) { return; }
        args.AcceptedOperation((sourceController == this || CanReceiveTabFrom(*sourceController, tab))
            ? winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move
            : winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::None);
        args.DragUIOverride().IsCaptionVisible(false);
        args.DragUIOverride().IsGlyphVisible(false);
        args.Handled(true);
    }

    void TabController::HandleTabStripDrop(xaml::DragEventArgs const& args)
    {
        auto tab = DraggedTab(args);
        auto* sourceController = m_host.findTabControllerForTab ? m_host.findTabControllerForTab(tab) : nullptr;
        if (!sourceController) { return; }
        const bool reordering = sourceController == this;
        if (reordering && IsTabListDrag(args)) { return; }

        auto tabView = m_host.mainTabView;
        const auto pointer = args.GetPosition(tabView);
        int32_t index = 0;
        for (auto const& item : tabView.TabItems())
        {
            if (reordering && item == tab) { continue; }
            auto target = item.as<controls::TabViewItem>();
            const auto bounds = target.TransformToVisual(tabView).TransformBounds(
                { 0, 0, static_cast<float>(target.ActualWidth()), static_cast<float>(target.ActualHeight()) });
            if (pointer.X < bounds.X + bounds.Width / 2) { break; }
            ++index;
        }
        bool moved = false;
        if (reordering)
        {
            uint32_t oldIndex;
            auto items = tabView.TabItems();
            if (items.IndexOf(tab, oldIndex))
            {
                const auto newIndex = static_cast<uint32_t>(index);
                if (newIndex != oldIndex)
                {
                    items.RemoveAt(oldIndex);
                    items.InsertAt(newIndex, tab);
                }
                tabView.SelectedItem(tab);
                moved = true;
            }
        }
        else { moved = TransferTabFrom(*sourceController, tab, index); }
        args.AcceptedOperation(moved
            ? winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move
            : winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::None);
        args.Handled(true);
    }

    void TabController::HandleTabDroppedOutside(controls::TabView const& sender,
        controls::TabViewTabDroppedOutsideEventArgs const& args)
    {
        if (sender != m_host.mainTabView || TabDragKeyboard.cancelled || (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
            || (GetAsyncKeyState(VK_LBUTTON) & 0x8000))
        {
            return;
        }
        auto tab = args.Tab();
        if (!CanTransferTab(tab, true) || !m_host.tearOutTabToNewWindow) { return; }

        std::optional<winrt::Windows::Graphics::RectInt32> targetBounds;
        POINT cursor{};
        if (GetCursorPos(&cursor))
        {
            HWND hwnd = m_host.getWindowHandle ? m_host.getWindowHandle() : nullptr;
            WINDOWPLACEMENT placement{};
            placement.length = sizeof(placement);
            RECT normalBounds{};
            if (hwnd && GetWindowPlacement(hwnd, &placement))
            {
                normalBounds = placement.rcNormalPosition;
            }

            MONITORINFO monitorInfo{};
            monitorInfo.cbSize = sizeof(monitorInfo);
            if (GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitorInfo))
            {
                if (const auto bounds = urpdf::ResolveTabTearOutPlacement(normalBounds, monitorInfo.rcWork,
                    cursor, { m_tabDragOffset.X, m_tabDragOffset.Y }))
                {
                    targetBounds = winrt::Windows::Graphics::RectInt32{
                        static_cast<int32_t>(bounds->left), static_cast<int32_t>(bounds->top),
                        static_cast<int32_t>(bounds->right - bounds->left), static_cast<int32_t>(bounds->bottom - bounds->top) };
                }
            }
        }
        m_host.tearOutTabToNewWindow(tab, targetBounds);
    }

    void TabController::CloseIfEmpty()
    {
        if (!IsClosed() && !IsBusyOpening() && m_host.mainTabView.TabItems().Size() == 0 && m_host.closeWindow)
        {
            m_host.closeWindow();
        }
    }

    void TabController::CloseTab(controls::TabViewItem const& tab)
    {
        if (!tab) { return; }

        auto tabView = m_host.mainTabView;

        auto openedTab = m_openedTabs.find(tab);
        if (openedTab != m_openedTabs.end())
        {
            if (m_host.renderController) { m_host.renderController->CancelPendingZoomRenderFor(openedTab->second); }
            if (m_host.selectionController)
            {
                m_host.selectionController->ClearPageTextSelection(openedTab->second);
                m_host.selectionController->ClearPageImageSelection(openedTab->second);
            }
            if (m_host.searchController) { m_host.searchController->CancelPendingSearchDebounce(openedTab->second); }
            openedTab->second->ResetSearchSession();
            openedTab->second->CancelWork();
            if (m_host.overlayController) { m_host.overlayController->ClearPageOverlays(openedTab->second->m_documentId); }
            if (m_host.renderController) { m_host.renderController->ClearDocumentCache(openedTab->second->m_documentId); }
            if (m_host.clearSidebarCache) { m_host.clearSidebarCache(openedTab->second->m_documentId); }
            m_openedTabs.erase(openedTab);
        }

        uint32_t index;
        if (tabView.TabItems().IndexOf(tab, index))
        {
            tabView.TabItems().RemoveAt(index);
        }

        if (tabView.TabItems().Size() == 0 && !IsClosed())
        {
            if (m_host.closeWindow) { m_host.closeWindow(); }
        }
        else if (!IsClosed() && m_openedTabs.empty() && m_host.fullscreenController && m_host.fullscreenController->IsFullscreen())
        {
            m_host.fullscreenController->ExitFullscreen();
        }
    }

    void TabController::HandleEmptyTabDragOver(xaml::DragEventArgs const& args)
    {
        if (args.DataView().Contains(winrt::Windows::ApplicationModel::DataTransfer::StandardDataFormats::StorageItems()))
        {
            args.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Copy);
            m_host.emptyTabDropHint.Visibility(xaml::Visibility::Visible);
        }
        else
        {
            args.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::None);
        }
    }

    void TabController::HandleEmptyTabDragLeave()
    {
        m_host.emptyTabDropHint.Visibility(xaml::Visibility::Collapsed);
    }

    void TabController::OpenDroppedStorageItems(
        foundation::Collections::IVectorView<storage::IStorageItem> const& storageItems,
        winrt::weak_ref<controls::TabViewItem> targetTab)
    {
        if (!m_host.openController) { return; }
        for (auto const& item : storageItems)
        {
            auto file = item.try_as<storage::StorageFile>();
            if (file && IsPdfFile(file))
            {
                urpdf::WindowCreationOptions document;
                document.file = file;
                m_host.openController->OpenDocument(document, std::exchange(targetTab, {}));
            }
        }
    }
}
