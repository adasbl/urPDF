#pragma once

// Project
#include "Core/DocumentContextMenu.h"
#include "Core/PageImages.h"
#include "Core/PageLinks.h"
#include "Core/PageText.h"
#include "Pdf/MuPdfRuntime.h"
#include "PdfPageLayout.h"
#include "Rendering/PdfDocumentSession.h"

// Standard C++
#include <atomic>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>

namespace winrt::urPDF::implementation
{
    namespace xaml        = winrt::Microsoft::UI::Xaml;
    namespace controls    = winrt::Microsoft::UI::Xaml::Controls;
    namespace dispatching = winrt::Microsoft::UI::Dispatching;
    namespace foundation  = winrt::Windows::Foundation;

    class DocumentSearchController;
    class PageImageExporter;
    class PageOverlayController;
    class WindowFullscreenController;

    // Elements for each entry in urpdf::DocumentContextMenuItems. An entry without an
    // element is never shown, so separators only count sections the menu can display.
    struct DocumentContextMenuParts
    {
        xaml::UIElement copyImage{ nullptr };
        xaml::UIElement saveImageAs{ nullptr };
        xaml::UIElement openLink{ nullptr };
        xaml::UIElement copyLinkAddress{ nullptr };
        xaml::UIElement goToPage{ nullptr };
        xaml::UIElement copy{ nullptr };
        xaml::UIElement findSelection{ nullptr };
        xaml::UIElement selectAll{ nullptr };
        xaml::UIElement copyPageText{ nullptr };
        xaml::UIElement copyPageAsImage{ nullptr };
        xaml::UIElement savePageAsImage{ nullptr };
        xaml::UIElement findInDocument{ nullptr };
        xaml::UIElement zoom{ nullptr };
        xaml::UIElement rotate{ nullptr };
        xaml::UIElement bookView{ nullptr };
        xaml::UIElement print{ nullptr };
        xaml::UIElement showInFileExplorer{ nullptr };
        xaml::UIElement copyFilePath{ nullptr };

        xaml::UIElement linkSeparator{ nullptr };
        xaml::UIElement textSeparator{ nullptr };
        xaml::UIElement pageSeparator{ nullptr };
        xaml::UIElement viewSeparator{ nullptr };
        xaml::UIElement fileSeparator{ nullptr };
    };

    class PageSelectionController final
    {
    public:
        struct Host
        {
            dispatching::DispatcherQueue dispatcher{ nullptr };
            controls::ScrollViewer pdfScrollViewer{ nullptr };
            controls::ItemsRepeater pagesRepeater{ nullptr };
            winrt::urPDF::PdfPageLayout pagesLayout{ nullptr };
            controls::MenuFlyout documentContextMenu{ nullptr };
            DocumentContextMenuParts documentContextMenuParts;
            controls::Grid settingsOverlay{ nullptr };
            winrt::Microsoft::UI::Xaml::UIElement printOverlay{ nullptr };
            controls::Frame rootFrame{ nullptr };
            std::shared_ptr<urpdf::MuPdfRuntime> runtime;
            std::shared_ptr<std::atomic<bool>> workCancelled;
            PageOverlayController* overlayController{ nullptr };
            PageImageExporter* imageExporter{ nullptr };
            DocumentSearchController* searchController{ nullptr };
            WindowFullscreenController* fullscreenController{ nullptr };

            std::function<bool()> isClosed;
            std::function<std::shared_ptr<PdfDocumentSession>()> selectedSession;
            std::function<std::shared_ptr<PdfDocumentSession>()> presentedSession;
            std::function<bool(std::shared_ptr<PdfDocumentSession> const&, std::uint64_t)> ownsDocument;
            std::function<bool()> isViewStatePending;
            std::function<double()> getRasterizationScale;
            std::function<void(int32_t)> scrollToPage;
            std::function<void()> notifyNavigation;
        };

        explicit PageSelectionController(Host host);
        ~PageSelectionController();

        PageSelectionController(PageSelectionController const&) = delete;
        PageSelectionController& operator=(PageSelectionController const&) = delete;

        void Shutdown() noexcept;

        void SetAllowSelectingImages(bool allow);
        void EnsurePageText(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex, bool prioritize = false);

        void SelectAll();
        bool HasSelection();
        bool HasImageSelection();
        bool CopySelectionText();
        bool CopySelectedImage();

        void ClearPageTextSelection(std::shared_ptr<PdfDocumentSession> const& session);
        void ClearPageImageSelection(std::shared_ptr<PdfDocumentSession> const& session);
        void CancelSelectionCopy(std::shared_ptr<PdfDocumentSession> const& session) noexcept;
        void ClearLastPageTextClick() noexcept;
        void HandleOverlaysClearing(std::uint64_t documentId);
        void HandleWindowDeactivated();
        void HandleScrollViewerUnloaded();
        void HandleViewChanged();
        bool IsDragging() const noexcept;

        void HandleCopyPdfTextAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void HandleSelectAllPdfTextAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void HandleClearPdfSelectionAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void HandleScrollViewerTapped(xaml::Input::TappedRoutedEventArgs const& args);
        void HandleScrollViewerContextRequested(xaml::Input::ContextRequestedEventArgs const& args);
        // The selected document the open context menu was opened on, or null after a tab switch.
        std::shared_ptr<PdfDocumentSession> ContextMenuSession() const;
        std::optional<int32_t> ContextMenuPage() const;
        void HandleCopyImageMenuItemClick();
        void HandleContextMenuCopyClick();
        void HandleContextMenuFindSelectionClick();
        void HandleContextMenuSelectAllClick();
        void HandleContextMenuOpenLinkClick();
        void HandleContextMenuCopyLinkAddressClick();
        void HandleContextMenuGoToPageClick();
        void HandleContextMenuCopyPageTextClick();
        void HandleTextSelectionLayerPointerEntered(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void HandleTextSelectionLayerPointerPressed(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void HandleTextSelectionLayerPointerMoved(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void HandlePageTextPointerMoved(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void HandlePageTextPointerReleased(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void HandlePageTextPointerCanceled(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void HandlePageTextDoubleTapped(xaml::Input::DoubleTappedRoutedEventArgs const& args);

    private:
        struct PageTextClick
        {
            std::weak_ptr<PdfDocumentSession> session;
            foundation::Point position;
            std::uint64_t timestamp;
            int32_t page;
        };

        struct PageTextDrag
        {
            xaml::UIElement capture;
            xaml::UIElement manipulationLayer;
            xaml::Input::Pointer pointer;
            PageTextClick press;
            foundation::Point position;
            bool byWord{ false };
            bool moved{ false };
        };

        struct PendingSelectionCopy
        {
            std::weak_ptr<PdfDocumentSession> session;
            int32_t nextPage{ 0 };
            DWORD clipboardSequence{ 0 };
        };

        struct PendingPageTextCopy
        {
            std::weak_ptr<PdfDocumentSession> session;
            int32_t page{ 0 };
            DWORD clipboardSequence{ 0 };
        };

        // What the open document context menu acts on, captured when it opened.
        struct ContextMenuTarget
        {
            std::weak_ptr<PdfDocumentSession> session;
            std::optional<int32_t> page;
            std::optional<urpdf::PageLink> link;
            std::wstring findQuery;
        };

        bool IsClosed() const;
        bool IsTextInputFocused() const;
        urpdf::DocumentContextMenuItems ApplyDocumentContextMenuItems(urpdf::DocumentContextMenuItems items) const;
        void StartNextPageTextLoad();
        void CompletePageTextLoad(std::weak_ptr<PdfDocumentSession> const& weakSession, std::uint64_t documentId,
            int32_t pageIndex, std::uint64_t requestId, urpdf::PageText text, bool loaded, std::exception_ptr error);
        void ResolvePendingTextPositions(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex);
        void UpdateWordTextSelection(std::shared_ptr<PdfDocumentSession> const& session);
        void SetPageTextSelection(std::shared_ptr<PdfDocumentSession> const& session, std::optional<urpdf::TextSelection> selection);
        void SetSelectedPageImage(std::shared_ptr<PdfDocumentSession> const& session, std::optional<urpdf::PageImageSelection> selection);
        void SelectPageWordOrImage(std::shared_ptr<PdfDocumentSession> const& session, urpdf::PendingTextPosition target);
        void ResolvePendingImageClick(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex);
        void ContinueSelectionCopy();
        void ContinuePageTextCopy();
        bool OwnsPageTextPointer(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args) const;
        std::optional<urpdf::PendingTextPosition> PageTextPositionAtPointer(std::shared_ptr<PdfDocumentSession> const& session,
            foundation::Point viewPosition, bool requireInsidePage = false);
        void UpdatePageTextDrag(foundation::Point position);
        void ScrollPageTextDragAtEdge();
        void EndPageTextDrag(bool released = false);

        Host m_host;
        std::shared_ptr<bool> m_alive{ std::make_shared<bool>(true) };
        bool m_isPageTextLoadRunning{ false };
        std::deque<std::pair<std::weak_ptr<PdfDocumentSession>, int32_t>> m_pageTextLoadQueue;
        bool m_allowSelectingImages{ true };
        std::optional<PageTextDrag> m_pageTextDrag;
        std::optional<PageTextClick> m_lastPageTextClick;
        dispatching::DispatcherQueueTimer m_pageTextScrollTimer{ nullptr };
        std::optional<PendingSelectionCopy> m_pendingSelectionCopy;
        std::optional<PendingPageTextCopy> m_pendingPageTextCopy;
        ContextMenuTarget m_contextMenuTarget;
    };
}
