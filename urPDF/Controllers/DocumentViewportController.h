#pragma once

// Project
#include "Core/DocumentViewState.h"
#include "PdfPageLayout.h"
#include "Rendering/PageRenderTypes.h"
#include "Rendering/PdfDocumentSession.h"

// Standard C++
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace winrt::urPDF::implementation
{
    namespace xaml        = winrt::Microsoft::UI::Xaml;
    namespace controls    = winrt::Microsoft::UI::Xaml::Controls;
    namespace dispatching = winrt::Microsoft::UI::Dispatching;
    namespace foundation  = winrt::Windows::Foundation;

    class PageOverlayController;
    class PageRenderController;
    class PageSelectionController;

    class DocumentViewportController final
    {
    public:
        struct Host
        {
            dispatching::DispatcherQueue dispatcher{ nullptr };
            controls::ScrollViewer pdfScrollViewer{ nullptr };
            controls::ItemsRepeater pagesRepeater{ nullptr };
            winrt::urPDF::PdfPageLayout pagesLayout{ nullptr };
            controls::SplitButton fitPageSplitButton{ nullptr };
            controls::PathIcon fitVerticallyIcon{ nullptr };
            controls::PathIcon fitHorizontallyIcon{ nullptr };
            controls::Border emptyTabDropZone{ nullptr };
            PageOverlayController* overlayController{ nullptr };
            PageRenderController* renderController{ nullptr };
            PageSelectionController* selectionController{ nullptr };

            std::function<bool()> isClosed;
            std::function<std::shared_ptr<PdfDocumentSession>()> selectedSession;
            std::function<bool()> isOpeningDocument;
            std::function<int32_t()> displayPageNumber;
            std::function<void(int32_t)> setDisplayPageNumber;
            std::function<void(int32_t)> setDisplayPageCount;
            std::function<void()> viewSettled;
            std::function<void()> updateTitleBarPassthroughRegions;
        };

        explicit DocumentViewportController(Host host);
        ~DocumentViewportController();

        DocumentViewportController(DocumentViewportController const&) = delete;
        DocumentViewportController& operator=(DocumentViewportController const&) = delete;

        void Shutdown() noexcept;

        int LayoutRotation() const noexcept;
        bool IsViewStatePending() const noexcept;
        bool IsBusyWithNonRestoreViewChange() const noexcept;
        std::shared_ptr<PdfDocumentSession> PresentedSession() const noexcept;

        bool CanTransferSession(std::shared_ptr<PdfDocumentSession> const& session, bool isSelectedTab, bool allowViewRestore);
        void DetachSessionPresentation(std::shared_ptr<PdfDocumentSession> const& session);
        void ResetPresentation();
        void PresentEmptyView();

        void SuspendZoomForDocumentOpen();
        void ResumeZoomAfterDocumentOpen();

        void ReadViewGeometry(std::shared_ptr<PdfDocumentSession> const& session,
            std::vector<urpdf::PageRect>& pages, urpdf::ViewportGeometry& viewport);
        std::optional<int32_t> VisiblePageNumber(std::shared_ptr<PdfDocumentSession> const& session);
        void SaveViewState(std::shared_ptr<PdfDocumentSession> const& session);
        void SavePresentedViewState();
        bool HasViewGeometry(std::shared_ptr<PdfDocumentSession> const& session);
        void RestoreViewState(std::shared_ptr<PdfDocumentSession> const& session);
        void CancelPendingViewStateSave();
        void PrepareSidebarResize(double widthChange);
        bool IsPageVisible(int32_t page) const;
        bool ScrollToPage(int32_t page, double x = -1, double y = 0);
        void SyncFitPageSplitButtonVisuals();
        void RotateClockwise();
        void RotateCounterclockwise();
        void ResetZoom();

        void HandleScrollViewerViewChanged(controls::ScrollViewer const& scrollViewer,
            controls::ScrollViewerViewChangedEventArgs const& args);
        void HandlePageNumberBoxValueChanged(controls::NumberBoxValueChangedEventArgs const& args);
        void HandleNextPageButtonClick();
        void HandlePreviousPageButtonClick();
        void HandleRotateButtonClick();
        void HandleZoomInButtonClick();
        void HandleZoomOutButtonClick();
        void HandleFitPageSplitButtonClick();
        void HandleFitVerticallyMenuItemClick();
        void HandleFitHorizontallyMenuItemClick();
        void HandleBookViewButtonClick();

    private:
        struct PendingPageFit
        {
            int pageNumber{ 1 };
            bool bookView{ false };
        };

        enum class ViewRestorePhase { None, Layout, Geometry, Zoom, Offsets };

        bool IsClosed() const;
        std::optional<urpdf::DocumentViewState> CaptureViewState(std::shared_ptr<PdfDocumentSession> const& session);
        void UpdatePageCounter(std::shared_ptr<PdfDocumentSession> const& session);
        urpdf::ViewStateGuard::Operation DeferViewStateSave(std::shared_ptr<PdfDocumentSession> const& session,
            bool keepRenderView = false);
        bool IsCurrentViewOperation(std::shared_ptr<PdfDocumentSession> const& session, urpdf::ViewStateGuard::Operation operation);
        void FinishViewStateChange(std::shared_ptr<PdfDocumentSession> const& session, urpdf::ViewStateGuard::Operation operation);
        void QueuePendingViewStateSave();
        void AdvanceViewStateChange(std::shared_ptr<PdfDocumentSession> const& session, urpdf::ViewStateGuard::Operation operation);
        void RebuildPagesContainer(std::shared_ptr<PdfDocumentSession> const& session,
            std::vector<PageSlot> const& pages, urpdf::ViewStateGuard::Operation operation);
        void UpdateFitPageSplitButtonPresentation();
        void ApplyPageFit(urpdf::PageFitMode mode);
        void Rotate(int degrees);

        Host m_host;
        std::shared_ptr<bool> m_alive{ std::make_shared<bool>(true) };
        std::weak_ptr<PdfDocumentSession> m_presentedSession;
        urpdf::ViewStateGuard m_viewStateGuard;
        bool m_isViewChanging{ false };
        bool m_pageNavigationPending{};
        bool m_fitAfterNavigation{};
        std::weak_ptr<PdfDocumentSession> m_pendingLayoutViewSaveSession;
        std::optional<double> m_pendingLayoutViewOffsetX;
        std::optional<double> m_pendingLayoutViewOffsetY;
        std::optional<double> m_pendingLayoutViewZoom;
        std::optional<std::array<double, 10>> m_pendingViewSnapshot;
        ViewRestorePhase m_viewRestorePhase{ ViewRestorePhase::None };
        std::optional<urpdf::DocumentViewState> m_pendingRestoreState;
        bool m_pendingRestoreHasAnchor{ false };
        std::optional<PendingPageFit> m_pendingPageFit;
        urpdf::PageFitMode m_lastPageFitMode{ urpdf::PageFitMode::Vertical };
        bool m_viewOperationReady{ false };
        bool m_layoutViewSaveQueued{ false };
        xaml::Media::CompositionTarget::Rendering_revoker m_viewStateRenderingRevoker;
        bool m_zoomWasEnabled{ false };
        int m_layoutRotation{ 0 };
        foundation::Collections::IObservableVector<foundation::IInspectable> m_pageRepeaterItems{ nullptr };

        winrt::event_token m_fitButtonLoadedToken{};
        winrt::event_token m_fitButtonIsEnabledChangedToken{};
        winrt::event_token m_scrollViewerLayoutUpdatedToken{};
    };
}
