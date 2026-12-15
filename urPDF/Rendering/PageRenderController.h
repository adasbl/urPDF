#pragma once

// Project
#include "Core/PageRenderQueue.h"
#include "Pdf/MuPdfRuntime.h"
#include "PdfPageLayout.h"
#include "Rendering/PageBitmapCache.h"
#include "Rendering/PageRenderTypes.h"
#ifdef URPDF_RENDER_BENCHMARK
#include "Rendering/RenderBenchmark.h"
#endif
#include "Rendering/PdfDocumentSession.h"

// Standard C++
#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

namespace winrt::urPDF::implementation
{
    namespace xaml        = winrt::Microsoft::UI::Xaml;
    namespace controls    = winrt::Microsoft::UI::Xaml::Controls;
    namespace dispatching = winrt::Microsoft::UI::Dispatching;

    class PageOverlayController;
    struct SoftwareTileBitmap;

    class PageRenderController final
    {
    public:
        struct Host
        {
            dispatching::DispatcherQueue dispatcher{ nullptr };
            controls::ScrollViewer pdfScrollViewer{ nullptr };
            controls::ItemsRepeater pagesRepeater{ nullptr };
            winrt::urPDF::PdfPageLayout pagesLayout{ nullptr };
            std::shared_ptr<urpdf::MuPdfRuntime> runtime;
            std::shared_ptr<std::atomic<bool>> workCancelled;
            PageOverlayController* overlayController{ nullptr };
            // Enable only when the page template can present the detail layer.
            bool tileLayerAvailable{ false };

            std::function<bool()> isClosed;
            std::function<std::shared_ptr<PdfDocumentSession>()> selectedSession;
            std::function<bool(std::shared_ptr<PdfDocumentSession> const&, std::uint64_t)> ownsDocument;
            std::function<int()> layoutRotation;
            std::function<bool()> isOpeningDocument;
            std::function<bool()> isViewStatePending;
            std::function<void()> updateTitleBarPassthroughRegions;
        };

        explicit PageRenderController(Host host);
        ~PageRenderController();

        PageRenderController(PageRenderController const&) = delete;
        PageRenderController& operator=(PageRenderController const&) = delete;

        void Shutdown() noexcept;

        void RenderVisiblePagesAsync();
        void DetachRenderView();
        void RequestTileRefresh();
        void ReleaseSlotsOutsideRange(std::shared_ptr<PdfDocumentSession> const& session, PageViewRange range = {});
        void RestoreSlotsFromCache(std::shared_ptr<PdfDocumentSession> const& session);
        void ClearDocumentCache(std::uint64_t documentId);
        RenderMemoryMetrics GetMemoryMetrics() const;
        // UI thread. Detailed sampling is opt-in. Process memory is queried separately.
        void SetDiagnosticsEnabled(bool enabled);
        urpdf::RenderDiagnostics const& Diagnostics() const noexcept { return m_diagnostics; }

        void AttachDpiObserver();
        void DetachDpiObserver();
        void NotifyNavigation();
        void RequestDpiRefreshIfPending();
        double GetRasterizationScale();

        void TryRecordFirstVisiblePage(std::shared_ptr<PdfDocumentSession> const& session);
        void UpdateRenderZoom(std::shared_ptr<PdfDocumentSession> const& session, double zoom, bool isIntermediate);
        void CancelPendingZoomRender();
        void CancelPendingZoomRenderFor(std::shared_ptr<PdfDocumentSession> const& session);

    private:
        bool IsClosed() const;
        std::vector<PageRenderRequest> BuildRenderQueue(int32_t pageCount, PageViewRange& viewRange,
            urpdf::ViewportGeometry const& viewport);
        void RequestDpiRefresh();
        void ApplyPendingDpiRefresh();
        void ApplyPendingRenderZoom();
        using Ticket = urpdf::PageRenderQueue::Ticket;
        std::optional<urpdf::PageRenderTarget> PlanPage(std::shared_ptr<PdfDocumentSession> const& session,
            int pageIndex, bool visible, double dpi);
        void ApplyPageBitmap(std::shared_ptr<PdfDocumentSession> const& session,
            PageBitmapCacheKey const& key, PageBitmap const& bitmap);
        void RestoreBase(std::shared_ptr<PdfDocumentSession> const& session, PageBitmapCacheKey const& key);
        void RecordPageRenderMetrics(std::shared_ptr<PdfDocumentSession> const& session, PageBitmapCacheKey const& key,
            urpdf::RenderJobResult const& metrics) noexcept;
        bool QueueBase(std::shared_ptr<PdfDocumentSession> const& session, Ticket const& job);
        bool QueueTile(std::shared_ptr<PdfDocumentSession> const& session, Ticket const& job, urpdf::PixmapBounds bounds);
        bool Current(std::shared_ptr<PdfDocumentSession> const& session, Ticket const& job);
        void CompletePageRender(std::shared_ptr<PdfDocumentSession> const& session, Ticket const& job,
            urpdf::RenderJobResult metrics, std::optional<SoftwarePageBitmap> bitmap, std::exception_ptr error);
        void CompleteTile(std::shared_ptr<PdfDocumentSession> const& session, Ticket const& job,
            SoftwareTileBitmap& bitmap, std::exception_ptr error);

        Host m_host;
        std::shared_ptr<bool> m_alive{ std::make_shared<bool>(true) };
#ifdef URPDF_RENDER_BENCHMARK
        RenderBenchmark m_benchmark;
        PageBitmapCache m_pageBitmapCache{ m_benchmark.budget };
#else
        PageBitmapCache m_pageBitmapCache;
#endif
        urpdf::RenderDiagnostics m_diagnostics;
        urpdf::PageRenderQueue m_queue;
        urpdf::TileSwap m_tileSwap;
        dispatching::DispatcherQueueTimer m_swapTimer{ nullptr };
        xaml::FrameworkElement::SizeChanged_revoker m_sizeChanged;
        std::size_t m_pendingPageBytes{};
        urpdf::PagePixelLimits m_pageLimits;
        xaml::XamlRoot m_observedXamlRoot{ nullptr };
        xaml::XamlRoot::Changed_revoker m_xamlRootChangedRevoker;
        dispatching::DispatcherQueueTimer m_dpiRenderTimer{ nullptr };
        double m_lastRasterizationScale{ 1.0 };
        urpdf::DpiRefresh m_dpiRefresh;
        dispatching::DispatcherQueueTimer m_zoomRenderTimer{ nullptr };
        std::weak_ptr<PdfDocumentSession> m_pendingZoomSession;
        bool m_tileRefreshQueued{};
        bool m_zoomIsIntermediate{ false };
        bool m_zoomDebounceElapsed{ false };
    };
}
