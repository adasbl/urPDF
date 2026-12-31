#pragma once

// Project
#include "Pdf/MuPdfRuntime.h"
#include "Rendering/PdfDocumentSession.h"
#include "Startup/WindowCreationOptions.h"

// Standard C++
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

namespace winrt::urPDF::implementation
{
    namespace xaml       = winrt::Microsoft::UI::Xaml;
    namespace controls   = winrt::Microsoft::UI::Xaml::Controls;
    namespace foundation = winrt::Windows::Foundation;
    namespace storage    = winrt::Windows::Storage;

    class DefaultViewerPromptController;
    class DocumentOpenController;
    class DocumentSearchController;
    class DocumentViewportController;
    class PageOverlayController;
    class PageRenderController;
    class PageSelectionController;
    class WindowFullscreenController;

    class TabController final
    {
    public:
        struct Host
        {
            controls::TabView mainTabView{ nullptr };
            controls::Border emptyTabDropZone{ nullptr };
            controls::TextBlock emptyTabDropHint{ nullptr };
            winrt::Microsoft::UI::Windowing::AppWindow appWindow{ nullptr };
            std::shared_ptr<urpdf::MuPdfRuntime> runtime;
            WindowFullscreenController* fullscreenController{ nullptr };
            DefaultViewerPromptController* defaultViewerPromptController{ nullptr };
            PageOverlayController* overlayController{ nullptr };
            PageRenderController* renderController{ nullptr };
            DocumentSearchController* searchController{ nullptr };
            PageSelectionController* selectionController{ nullptr };
            DocumentViewportController* viewportController{ nullptr };
            DocumentOpenController* openController{ nullptr };

            bool createInitialEmptyTab{ true };
            std::function<bool()> isClosed;
            std::function<HWND()> getWindowHandle;
            std::function<void()> closeWindow;
            std::function<void()> bringToFront;
            std::function<void(std::shared_ptr<PdfDocumentSession> const&)> syncSearchBarToDocument;
            std::function<void(std::uint64_t)> clearSidebarCache;
            std::function<void()> refreshTabDragRegions;
            std::function<TabController*(controls::TabViewItem const&)> findTabControllerForTab;
            std::function<bool()> isWindowRegistered;
            std::function<void(winrt::Microsoft::UI::WindowId)> requestCloseEmptyWindow;
            std::function<void(controls::TabViewItem const&, std::optional<winrt::Windows::Graphics::RectInt32> const&)> tearOutTabToNewWindow;
        };

        static bool IsTabDragging() noexcept;
        static controls::TabViewItem CreateTabItem();

        explicit TabController(Host host);
        ~TabController();

        TabController(TabController const&) = delete;
        TabController& operator=(TabController const&) = delete;

        void Shutdown() noexcept;

        bool IsTabViewLoaded() const noexcept;
        std::shared_ptr<PdfDocumentSession> SelectedSession() const;
        bool OwnsDocument(std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId) const noexcept;
        bool HasOpenedTab(controls::TabViewItem const& tab) const;
        void ForEachOpenedSession(std::function<void(std::shared_ptr<PdfDocumentSession> const&)> const& callback) const;
        void PresentOpenedSession(std::shared_ptr<PdfDocumentSession> const& session,
            std::optional<winrt::weak_ref<controls::TabViewItem>> const& requestedTarget,
            controls::TabViewItem& outLoadingTabItem);
        void CloseFailedOpeningTab(controls::TabViewItem const& tab);

        bool CanDetachTab(controls::TabViewItem const& tab);
        bool CanTransferTab(controls::TabViewItem const& tab, bool allowViewRestore);
        std::shared_ptr<PdfDocumentSession> DetachTab(controls::TabViewItem const& tab);
        std::shared_ptr<PdfDocumentSession> DetachTabForTransfer(controls::TabViewItem const& tab, bool allowViewRestore);
        bool DetachEmptyTab(controls::TabViewItem const& tab);
        controls::TabViewItem AttachTab(std::shared_ptr<PdfDocumentSession> const& session, int32_t index,
            controls::TabViewItem const& transferredTab = nullptr);
        controls::TabViewItem AttachEmptyTab(controls::TabViewItem const& tab, int32_t index);
        bool CanReceiveTabFrom(TabController& source, controls::TabViewItem const& tab);
        bool TransferTabFrom(TabController& source, controls::TabViewItem const& tab, int32_t index);
        void CloseTab(controls::TabViewItem const& tab);
        void CloseIfEmpty();

        void HandleTabViewLoaded(controls::TabView const& tabView);
        void HandleAddButtonClick();
        void HandleSelectionChanged(controls::TabView const& tabView, controls::SelectionChangedEventArgs const& args);
        void HandleTabCloseRequested(controls::TabViewTabCloseRequestedEventArgs const& args);
        void HandleTabDragStarting(controls::TabView const& sender, controls::TabViewTabDragStartingEventArgs const& args);
        void HandleTabDragCompleted();
        void HandleTabStripDragOver(xaml::DragEventArgs const& args);
        void HandleTabStripDrop(xaml::DragEventArgs const& args);
        void HandleTabDroppedOutside(controls::TabView const& sender, controls::TabViewTabDroppedOutsideEventArgs const& args);
        void HandleEmptyTabDragOver(xaml::DragEventArgs const& args);
        void HandleEmptyTabDragLeave();
        void OpenDroppedStorageItems(foundation::Collections::IVectorView<storage::IStorageItem> const& storageItems,
            winrt::weak_ref<controls::TabViewItem> targetTab);

    private:
        bool IsClosed() const;
        bool IsBusyOpening() const;

        Host m_host;
        std::map<controls::TabViewItem, std::shared_ptr<PdfDocumentSession>> m_openedTabs;
        bool m_isTabViewLoaded{ false };
        bool m_createInitialEmptyTab{ true };
        winrt::Windows::Graphics::PointInt32 m_tabDragOffset{};
    };
}
