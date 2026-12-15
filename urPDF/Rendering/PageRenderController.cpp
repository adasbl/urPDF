#include "pch.h"

// Corresponding
#include "Rendering/PageRenderController.h"

// Project
#include "Core/BackgroundWork.h"
#include "Core/PageBitmapCacheKey.h"
#include "Core/PdfRenderScale.h"
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PageOverlayController.h"
#include "Rendering/PageOverlayRenderer.h"
#include "Rendering/PdfPageRasterizer.h"
#include "Rendering/PageRasterBounds.h"

// Standard C++
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <unordered_map>
#include <utility>

// Windows SDK / WinRT
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>
#include <psapi.h>

namespace imaging = winrt::Microsoft::UI::Xaml::Media::Imaging;

namespace
{
    constexpr int PrefetchPageCount = 2;
    constexpr int SlotRetainMarginPages = 3;
    constexpr auto ZoomRenderDebounce = std::chrono::milliseconds(200);
    constexpr auto DpiRenderDebounce = std::chrono::milliseconds(200);

    urpdf::ViewportGeometry ReadViewport(winrt::Microsoft::UI::Xaml::Controls::ScrollViewer const& scroll,
        winrt::Microsoft::UI::Xaml::Controls::ItemsRepeater const& repeater)
    {
        const auto offset = repeater.ActualOffset();
        return { scroll.HorizontalOffset(), scroll.VerticalOffset(), scroll.ViewportWidth(), scroll.ViewportHeight(),
            scroll.ZoomFactor(), offset.x, offset.y, scroll.ScrollableWidth(), scroll.ScrollableHeight() };
    }

    struct PageRenderResult
    {
        std::optional<winrt::urPDF::implementation::SoftwarePageBitmap> bitmap;
        winrt::urPDF::implementation::PageRenderMetrics metrics;
    };
}

namespace winrt::urPDF::implementation
{
    PageRenderController::PageRenderController(Host host)
        : m_host(std::move(host))
    {
        if (m_host.dispatcher)
        {
            std::weak_ptr<bool> weakAlive = m_alive;

            if (m_host.pdfScrollViewer)
            {
                m_sizeChanged = m_host.pdfScrollViewer.SizeChanged(winrt::auto_revoke, [this, weakAlive](auto const&, auto const&)
                {
                    if (!weakAlive.expired()) { RenderVisiblePagesAsync(); }
                });
            }

            m_swapTimer = m_host.dispatcher.CreateTimer();
            m_swapTimer.IsRepeating(false);
            m_swapTimer.Tick([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired() && m_tileSwap.Waiting()) { RenderVisiblePagesAsync(); }
            });

            m_zoomRenderTimer = m_host.dispatcher.CreateTimer();
            m_zoomRenderTimer.IsRepeating(false);
            m_zoomRenderTimer.Interval(ZoomRenderDebounce);
            m_zoomRenderTimer.Tick([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired())
                {
                    m_zoomDebounceElapsed = true;
                    ApplyPendingRenderZoom();
                }
            });

            m_dpiRenderTimer = m_host.dispatcher.CreateTimer();
            m_dpiRenderTimer.IsRepeating(false);
            m_dpiRenderTimer.Interval(DpiRenderDebounce);
            m_dpiRenderTimer.Tick([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired())
                {
                    ApplyPendingDpiRefresh();
                }
            });
        }
    }

    PageRenderController::~PageRenderController()
    {
        Shutdown();
    }

    bool PageRenderController::IsClosed() const
    {
        return !m_alive || (m_host.isClosed && m_host.isClosed());
    }

    void PageRenderController::Shutdown() noexcept
    {
        if (!m_alive) { return; }
        m_alive.reset();
        m_queue.Detach();
        m_sizeChanged.revoke();
        try { DetachDpiObserver(); } catch (...) {}
        try { CancelPendingZoomRender(); } catch (...) {}
        try { if (m_swapTimer) { m_swapTimer.Stop(); } } catch (...) {}
        m_swapTimer = nullptr;
        m_dpiRenderTimer = nullptr;
        m_zoomRenderTimer = nullptr;
        m_pageBitmapCache.Clear();
        m_host.overlayController = nullptr;
        m_host.runtime.reset();
        m_host.workCancelled.reset();
    }

    void PageRenderController::DetachRenderView()
    {
        m_dpiRefresh.ForgetPosition();
        m_tileSwap.Reset();
        if (m_swapTimer) { m_swapTimer.Stop(); }
        m_queue.Detach();
        m_pageBitmapCache.SetView({});
        if (m_host.overlayController) { m_host.overlayController->Tiles().Retain({}); }
    }

    void PageRenderController::ClearDocumentCache(std::uint64_t documentId)
    {
        if (m_host.selectedSession)
        {
            auto session = m_host.selectedSession();
            if (session && session->m_documentId == documentId) { DetachRenderView(); }
        }
        m_pageBitmapCache.ClearDocumentEntries(documentId);
    }

    RenderMemoryMetrics PageRenderController::GetMemoryMetrics() const
    {
        RenderMemoryMetrics result;
        result.cache = m_pageBitmapCache.GetMetrics();
        if (m_host.overlayController)
        {
            auto const& tiles = m_host.overlayController->Tiles();
            result.activeTileImages = tiles.ActiveCount();
            result.pooledTileImages = tiles.PooledCount();
            result.uncachedTileBytes = tiles.UncachedBytes(m_pageBitmapCache);
        }
        result.pendingPageBytes = m_queue.Busy() ? m_pendingPageBytes : 0;
        result.pendingTileBytes = m_pageBitmapCache.PendingTileBytes();
        if (auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr)
        {
            result.displayListCount = session->m_tilePages.RecordedCount();
            for (int i = session->m_retainedPageFirst; i <= session->m_retainedPageLast; ++i)
            {
                if (static_cast<std::size_t>(i) >= session->m_renderedPages.size()) { break; }
                auto const& slot = session->m_renderedPages[i];
                if (slot.bitmap && !m_pageBitmapCache.Contains(slot.bitmapKey))
                {
                    result.uncachedSlotBytes += slot.bitmap->source.PixelBuffer().Capacity();
                }
            }
        }
        PROCESS_MEMORY_COUNTERS_EX counters{};
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
        {
            result.workingSetBytes = counters.WorkingSetSize;
            result.privateBytes = counters.PrivateUsage;
        }
        return result;
    }

    std::vector<PageRenderRequest> PageRenderController::BuildRenderQueue(int32_t pageCount, PageViewRange& viewRange,
        urpdf::ViewportGeometry const& viewport)
    {
        std::vector<PageRenderRequest> renderQueue;
        viewRange = PageViewRange{};
        if (pageCount <= 0)
        {
            return renderQueue;
        }

        auto const& pageRects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout)->PageRects();
        const int32_t knownPages = (std::min)(pageCount, static_cast<int32_t>(pageRects.size()));

        const auto view = urpdf::ToLayoutViewport(viewport);
        if (!view || !knownPages) { return {}; }
        const double viewportTop = view->top;
        const double viewportBottom = view->top + view->height;

        int32_t firstVisible = -1;
        int32_t lastVisible = -1;
        for (int32_t i = 0; i < knownPages; ++i)
        {
            const auto& rect = pageRects[i];
            if (rect.Y + rect.Height >= viewportTop && rect.Y <= viewportBottom)
            {
                if (firstVisible < 0)
                {
                    firstVisible = i;
                }
                lastVisible = i;
            }
            else if (rect.Y > viewportBottom)
            {
                break;
            }
        }

        if (firstVisible < 0)
        {
            firstVisible = 0;
            for (int32_t i = 0; i < knownPages; ++i)
            {
                if (pageRects[i].Y + pageRects[i].Height >= viewportTop)
                {
                    firstVisible = i;
                    break;
                }
            }
            lastVisible = firstVisible;
        }

        for (int32_t i = firstVisible; i <= lastVisible; ++i)
        {
            const auto& rect = pageRects[i];
            const bool visible = rect.X < view->left + view->width && rect.X + rect.Width > view->left
                && rect.Y < viewportBottom && rect.Y + rect.Height > viewportTop;
            renderQueue.push_back({ i, visible ? PageRenderPriority::visible : PageRenderPriority::prefetch, i - firstVisible });
        }

        const int32_t prefetchPages = PrefetchPageCount * (std::max)(1, m_host.pagesLayout.ColumnCount());
        for (int32_t distance = 1; distance <= prefetchPages; ++distance)
        {
            if (lastVisible + distance < pageCount)
            {
                renderQueue.push_back(PageRenderRequest{ lastVisible + distance, PageRenderPriority::prefetch, distance });
            }
            if (firstVisible - distance >= 0)
            {
                renderQueue.push_back(PageRenderRequest{ firstVisible - distance, PageRenderPriority::prefetch, distance });
            }
        }

        std::stable_sort(renderQueue.begin(), renderQueue.end(), [](PageRenderRequest const& left, PageRenderRequest const& right)
        {
            if (left.priority != right.priority)
            {
                return left.priority < right.priority;
            }
            return left.distance < right.distance;
        });

        const int32_t retainMargin = prefetchPages + SlotRetainMarginPages;
        viewRange.firstVisible = firstVisible;
        viewRange.lastVisible = lastVisible;
        viewRange.keepFirst = (std::max)(0, firstVisible - retainMargin);
        viewRange.keepLast = (std::min)(pageCount - 1, lastVisible + retainMargin);

        return renderQueue;
    }

    void PageRenderController::ReleaseSlotsOutsideRange(std::shared_ptr<PdfDocumentSession> const& session, PageViewRange range)
    {
        if (range.lastVisible < range.firstVisible) { session->m_tilePages.Clear(); }
        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        const bool isCurrentTab = activeSession == session;

        const int32_t slotCount = static_cast<int32_t>(session->m_renderedPages.size());
        for (int32_t i = 0; i < slotCount; ++i)
        {
            auto& slot = session->m_renderedPages[i];
            // A retained slot must not keep an evicted offscreen image alive.
            if (i >= range.keepFirst && i <= range.keepLast
                && (!slot.bitmap || m_pageBitmapCache.Contains(slot.bitmapKey)))
            {
                continue;
            }
            if (!slot.bitmap && slot.state == PageRenderState::unloaded)
            {
                continue;
            }

            slot.bitmap.reset();
            slot.state = PageRenderState::unloaded;
            slot.bitmapKey = {};

            if (isCurrentTab && m_host.overlayController)
            {
                if (auto element = m_host.pagesRepeater.TryGetElement(i))
                {
                    m_host.overlayController->ConfigurePageElement(element, static_cast<std::size_t>(i));
                }
            }
        }
    }

    void PageRenderController::RestoreSlotsFromCache(std::shared_ptr<PdfDocumentSession> const& session)
    {
        const int32_t slotCount = static_cast<int32_t>(session->m_renderedPages.size());
        const int32_t first = (std::max)(0, session->m_retainedPageFirst);
        const int32_t last = (std::min)(slotCount - 1, session->m_retainedPageLast);
        const double dpi = GetRasterizationScale();
        for (int32_t i = first; i <= last; ++i)
        {
            if (auto page = PlanPage(session, i, false, dpi)) { RestoreBase(session, page->base); }
        }
    }

    void PageRenderController::RestoreBase(std::shared_ptr<PdfDocumentSession> const& session,
        PageBitmapCacheKey const& key)
    {
        auto& slot = session->m_renderedPages[key.pageIndex];
        if (slot.Ready(key, session->m_renderGeneration.load()))
        {
            ++session->m_slotBitmapReuses;
            return;
        }
        if (auto cached = m_pageBitmapCache.TryGetBitmap(key)) { ApplyPageBitmap(session, key, *cached); }
    }

    void PageRenderController::AttachDpiObserver()
    {
        if (IsClosed()) { return; }
        auto root = m_host.pdfScrollViewer.XamlRoot();
        if (!root || root == m_observedXamlRoot) { return; }

        DetachDpiObserver();
        m_observedXamlRoot = root;
        m_lastRasterizationScale = GetRasterizationScale();
        std::weak_ptr<bool> weakAlive = m_alive;
        m_xamlRootChangedRevoker = root.Changed(winrt::auto_revoke, [this, weakAlive](auto const& sender, auto const&)
            {
                if (weakAlive.expired() || IsClosed() || sender != m_observedXamlRoot) { return; }
                if (m_host.updateTitleBarPassthroughRegions) { m_host.updateTitleBarPassthroughRegions(); }
                const double scale = sender.RasterizationScale();
                if (!std::isfinite(scale) || scale <= 0.0 || scale == m_lastRasterizationScale) { return; }
                m_lastRasterizationScale = scale;
                RequestDpiRefresh();
            });

        // Initial attachment is not a monitor transition.
        RequestTileRefresh();
    }

    void PageRenderController::DetachDpiObserver()
    {
        m_xamlRootChangedRevoker.revoke();
        m_observedXamlRoot = nullptr;
        m_dpiRefresh = {};
        if (m_dpiRenderTimer) { m_dpiRenderTimer.Stop(); }
    }

    void PageRenderController::NotifyNavigation()
    {
        // An ordinary click without scrolling must not discard the stable position
        // needed for a later monitor transition.
        if (m_dpiRefresh.Pending() || (m_observedXamlRoot && GetRasterizationScale() != m_lastRasterizationScale))
        {
            m_dpiRefresh.ForgetPosition();
        }
    }

    void PageRenderController::RequestDpiRefresh()
    {
        if (IsClosed() || !m_observedXamlRoot) { return; }
        m_dpiRefresh.Begin();
        if (m_swapTimer) { m_swapTimer.Stop(); }
#ifdef URPDF_RENDER_BENCHMARK
        m_benchmark.Changed();
#endif
        if (m_dpiRenderTimer)
        {
            m_dpiRenderTimer.Stop();
            m_dpiRenderTimer.Start();
        }
    }

    void PageRenderController::RequestDpiRefreshIfPending()
    {
        if (m_dpiRefresh.Pending()) { RequestDpiRefresh(); }
    }

    void PageRenderController::ApplyPendingDpiRefresh()
    {
        if (IsClosed() || !m_observedXamlRoot || !m_dpiRefresh.Pending()) { return; }
        if ((m_host.isOpeningDocument && m_host.isOpeningDocument())
            || (m_host.isViewStatePending && m_host.isViewStatePending()))
        {
            return;
        }

        const auto scale = m_lastRasterizationScale;
        m_host.pdfScrollViewer.UpdateLayout();
        // UpdateLayout can synchronously start another DPI transition.
        if (!m_dpiRefresh.Pending() || scale != m_lastRasterizationScale || GetRasterizationScale() != scale) { return; }
        const auto view = ReadViewport(m_host.pdfScrollViewer, m_host.pagesRepeater);
        if (auto offsets = m_dpiRefresh.Settle(view))
        {
            // Arm the fallback first, since ViewChanged may also run synchronously.
            m_dpiRenderTimer.Start();
            if (m_host.pdfScrollViewer.ChangeView(offsets->x, offsets->y, nullptr, true)) { return; }
            m_dpiRenderTimer.Stop();
            m_dpiRefresh.Settle(view);
        }
        if (m_host.overlayController) { m_host.overlayController->RefreshRealizedPageOverlays(); }
        RenderVisiblePagesAsync();
    }

    double PageRenderController::GetRasterizationScale()
    {
        auto root = m_host.pdfScrollViewer ? m_host.pdfScrollViewer.XamlRoot() : nullptr;
        const double scale = root ? root.RasterizationScale() : 1.0;
        return std::isfinite(scale) && scale > 0.0 ? scale : 1.0;
    }

    std::optional<urpdf::PageRenderTarget> PageRenderController::PlanPage(
        std::shared_ptr<PdfDocumentSession> const& session, int pageIndex, bool visible, double dpi)
    {
        const int rotation = NormalizeRotation(session->m_viewState.rotation);
        if (!m_host.selectedSession || m_host.selectedSession() != session
            || (m_host.layoutRotation && m_host.layoutRotation() != rotation)
            || static_cast<std::size_t>(pageIndex) >= session->m_renderedPages.size()) { return {}; }
        auto const& rects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout)->PageRects();
        if (static_cast<std::size_t>(pageIndex) >= rects.size()) { return {}; }
        const auto& rect = rects[pageIndex];
        const auto bounds = session->m_renderedPages[pageIndex].pdfBounds;
        urpdf::PageTileOptions options;
#ifdef URPDF_RENDER_BENCHMARK
        options = m_benchmark.Options();
#endif
        auto border = urpdf::DefaultPageBorder;
        if (auto element = m_host.pagesRepeater.TryGetElement(pageIndex))
        {
            if (auto frame = element.try_as<winrt::Microsoft::UI::Xaml::Controls::Border>())
            {
                const auto t = frame.BorderThickness();
                border = { t.Left, t.Top, t.Right, t.Bottom };
            }
        }
        auto plan = MakePageRenderPlan(bounds, rotation, rect.Width, rect.Height, session->m_renderZoom, dpi,
            m_pageLimits.threshold, m_pageLimits.preview, border);
        // Keep the existing full-page resolution until a tile presenter is attached.
        // Also fall back when the requested raster exceeds MuPDF's coordinate range.
        if (!plan || (plan->mode == urpdf::PageRenderMode::tiled && !m_host.tileLayerAvailable))
        {
            const auto scale = RequestedPageScale(bounds, rotation, rect.Width, rect.Height,
                session->m_renderZoom, dpi, border);
            const int bucket = LimitedPageRenderScaleBucket(bounds, rotation, scale);
            fz_matrix transform;
            fz_irect box;
            if (!bucket || !TryPageRasterBounds(bounds, rotation, bucket, transform, box)) { return {}; }
            plan = urpdf::PageRenderPlan{ urpdf::PageRenderMode::fullPage, bucket,
                { box.x0, box.y0, box.x1, box.y1 }, std::nullopt };
        }
        const PageBitmapCacheKey base{ session->m_documentId, pageIndex, rotation,
            plan->previewBucket.value_or(plan->targetBucket),
            plan->previewBucket ? urpdf::PageBitmapKind::preview : urpdf::PageBitmapKind::fullPage };
        return urpdf::PageRenderTarget{ base, { rect.X, rect.Y, rect.Width, rect.Height }, *plan, options, visible, border };
    }

    void PageRenderController::ApplyPageBitmap(std::shared_ptr<PdfDocumentSession> const& session,
        PageBitmapCacheKey const& key, PageBitmap const& bitmap)
    {
        auto& slot = session->m_renderedPages[key.pageIndex];
        // Replacing a pinned base can free admission capacity even if the old
        // image is still resident as a stale cache entry.
        if (slot.bitmap && slot.bitmapKey != key) { m_queue.RetryAfterSwap(); }
        slot.bitmap = bitmap;
        slot.state = PageRenderState::ready;
        slot.bitmapKey = key;
        slot.generation = session->m_renderGeneration.load();
#ifdef URPDF_RENDER_BENCHMARK
        const auto attachStart = std::chrono::steady_clock::now();
#endif
        if (m_host.overlayController)
        {
            if (auto element = m_host.pagesRepeater.TryGetElement(key.pageIndex))
            {
                m_host.overlayController->ConfigurePageElement(element, static_cast<std::size_t>(key.pageIndex));
            }
        }
#ifdef URPDF_RENDER_BENCHMARK
        m_benchmark.Attach(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - attachStart).count());
#endif
    }

    void PageRenderController::RecordPageRenderMetrics(std::shared_ptr<PdfDocumentSession> const& session, PageRenderMetrics const& metrics) noexcept
    {
        auto& documentMetrics = session->m_renderMetrics;
        documentMetrics.lastRenderAttempt = metrics;
        documentMetrics.totalRenderMs += metrics.elapsedMs;
        switch (metrics.status)
        {
        case PageRenderOutcome::applied:
            ++documentMetrics.appliedRenderCount;
            break;
        case PageRenderOutcome::discarded:
            ++documentMetrics.discardedRenderCount;
            break;
        case PageRenderOutcome::error:
            ++documentMetrics.failedRenderCount;
            break;
        }

        if (metrics.pageNumber > 0 && static_cast<std::size_t>(metrics.pageNumber - 1) < session->m_renderedPages.size())
        {
            session->m_renderedPages[metrics.pageNumber - 1].lastRenderMetrics = metrics;
        }
    }

    void PageRenderController::RequestTileRefresh()
    {
        if (IsClosed() || !m_host.tileLayerAvailable || m_tileRefreshQueued) { return; }
        std::weak_ptr<bool> alive = m_alive;
        m_tileRefreshQueued = m_host.dispatcher.TryEnqueue([this, alive]
        {
            if (alive.expired()) { return; }
            m_tileRefreshQueued = false;
            RenderVisiblePagesAsync();
        });
    }

    void PageRenderController::RenderVisiblePagesAsync()
    {
        try
        {
            if (IsClosed() || !m_host.runtime || !m_host.workCancelled || m_host.workCancelled->load()
                || (m_host.isOpeningDocument && m_host.isOpeningDocument())
                || (m_host.isViewStatePending && m_host.isViewStatePending())) { return; }
            auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
            if (!session) { DetachRenderView(); return; }

            const auto generation = session->m_renderGeneration.load();
            const auto viewport = ReadViewport(m_host.pdfScrollViewer, m_host.pagesRepeater);
            // Keep the existing images during the gesture. In particular, do not
            // enumerate a newly visible full sheet at the old high render scale.
            if (m_pendingZoomSession.lock() == session && viewport.zoom != session->m_renderZoom) { return; }
            const auto dpi = GetRasterizationScale();
            // SizeChanged can arrive before XamlRoot.Changed. Keep the old visuals
            // and do not start a tile swap until both scale and offsets have settled.
            if (m_observedXamlRoot && dpi != m_lastRasterizationScale) { return; }
            const bool restoring = m_dpiRefresh.Pending();
            if (!m_dpiRefresh.Accept(viewport)) { return; }
            if (restoring) { m_dpiRenderTimer.Stop(); }
            PageViewRange range;
            const auto pages = BuildRenderQueue(session->m_pagecount, range, viewport);
            const auto visibleCount = std::count_if(pages.begin(), pages.end(), [](auto const& page)
            {
                return page.priority == PageRenderPriority::visible;
            });
            urpdf::PagePixelLimits limits;
#ifdef URPDF_RENDER_BENCHMARK
            limits = { m_benchmark.threshold, m_benchmark.preview };
#endif
            m_pageLimits = urpdf::VisiblePageLimits(m_pageBitmapCache.Budget(), visibleCount, limits);
            session->m_retainedPageFirst = range.keepFirst;
            session->m_retainedPageLast = range.keepLast;
            ReleaseSlotsOutsideRange(session, range);

            const auto now = urpdf::TileSwap::Clock::now();
#ifdef URPDF_RENDER_BENCHMARK
            m_benchmark.Begin(session->m_renderMetrics, session->m_documentId, generation,
                NormalizeRotation(session->m_viewState.rotation), viewport, dpi);
            urpdf::RenderCoverage coverage;
#endif
            urpdf::PageRenderView view;
            std::vector<std::pair<PageBitmapCacheKey, PageBitmap>> replacements;
            std::unordered_map<int, controls::Canvas> canvases;
            std::unordered_map<int, urpdf::LayoutViewport> visiblePages;
            const auto layout = urpdf::ToLayoutViewport(viewport);
            for (auto const& request : pages)
            {
                auto page = PlanPage(session, request.pageIndex, request.priority == PageRenderPriority::visible, dpi);
                if (!page)
                {
#ifdef URPDF_RENDER_BENCHMARK
                    if (request.priority == PageRenderPriority::visible) { ++coverage.missingPages; }
#endif
                    continue;
                }
                if (page->visible && layout)
                {
                    visiblePages.emplace(request.pageIndex, page->LocalViewport(*layout));
                }
                auto const& slot = session->m_renderedPages[request.pageIndex];
                const bool preview = page->visible && page->base.kind == urpdf::PageBitmapKind::preview;
                const urpdf::PageRasterGeometry* geometry = nullptr;
                if (preview && !slot.Ready(page->base, generation) && slot.bitmap
                    && slot.generation == generation && slot.bitmapKey.rotation == page->base.rotation
                    && slot.bitmapKey.documentId == page->base.documentId)
                {
                    // Lay out the new grid against its eventual preview, but keep the
                    // previous full-resolution image on screen until the same UI pass.
                    if (auto cached = m_pageBitmapCache.TryGetBitmap(page->base))
                    {
                        replacements.emplace_back(page->base, *cached);
                        geometry = &replacements.back().second.geometry;
                    }
                }
                else
                {
                    RestoreBase(session, page->base);
                    if (slot.Ready(page->base, generation)) { geometry = &slot.bitmap->geometry; }
                }
                if (geometry && preview && m_host.overlayController)
                {
                    if (auto canvas = m_host.overlayController->TileCanvasFor(*page, *slot.bitmap, generation))
                    {
                        canvases.emplace(request.pageIndex, canvas);
                    }
                }
                view.AddPage(viewport, *page, geometry);
#ifdef URPDF_RENDER_BENCHMARK
                if (page->visible) { ++coverage.pages; }
#endif
            }
            // The vertical page range also includes offscreen book neighbors and
            // sheets that switched back to a full-page bitmap after zooming out.
            session->m_tilePages.Retain([&](int index)
            {
                return std::any_of(view.requests.begin(), view.requests.end(), [index](auto const& request)
                {
                    return request.key.pageIndex == index && request.priority == urpdf::BitmapPriority::preview;
                });
            });
            view.Prioritize();
#ifdef URPDF_RENDER_BENCHMARK
            const auto observed = view.requests;
            const auto visiblePixels = [&](urpdf::BitmapRequest const& r)
            {
                if (r.priority != urpdf::BitmapPriority::visibleTile) { return 0.0; }
                return urpdf::VisibleTilePixels(*r.tile, visiblePages.at(r.key.pageIndex));
            };
#endif
            m_queue.Update(view.wanted, generation, m_pageBitmapCache.GetMetrics().bytes);
            const auto baseReady = [&](PageBitmapCacheKey const& key)
            {
                return session->m_renderedPages[key.pageIndex].Ready(key, generation) || m_pageBitmapCache.Contains(key);
            };
            const auto previousDeadline = m_tileSwap.Waiting() ? m_tileSwap.Deadline() : urpdf::TileSwap::Clock::time_point{};
            const auto presentation = m_tileSwap.Evaluate({ session->m_documentId, generation,
                NormalizeRotation(session->m_viewState.rotation), session->m_renderZoom, dpi }, view.wanted, now,
                [&](auto const& key)
                {
                    return key.kind == urpdf::PageBitmapKind::tile ? m_pageBitmapCache.Contains(key) : baseReady(key);
                }, [&](auto const& key) { return m_queue.Blocked(key); });
            const bool waiting = presentation == urpdf::TilePresentation::waiting;
            if (waiting)
            {
                if (m_host.overlayController) { m_host.overlayController->Tiles().ProtectPrevious(view.wanted, visiblePages); }
                if (m_swapTimer && (!m_swapTimer.IsRunning() || previousDeadline != m_tileSwap.Deadline()))
                {
                    m_swapTimer.Stop();
                    m_swapTimer.Interval(std::chrono::ceil<std::chrono::milliseconds>(m_tileSwap.Deadline() - now));
                    m_swapTimer.Start();
                }
            }
            else
            {
                if (m_swapTimer) { m_swapTimer.Stop(); }
                for (auto const& [key, bitmap] : replacements) { ApplyPageBitmap(session, key, bitmap); }
                if (presentation != urpdf::TilePresentation::progressive) { m_queue.RetryAfterSwap(); }
                if (m_host.overlayController) { m_host.overlayController->Tiles().Retain(view.wanted); }
            }
            // Only the cache sees these pins. The queue keeps the actual request priorities.
            for (auto const& [index, visible] : visiblePages)
            {
                const auto& slot = session->m_renderedPages[index];
                if (slot.bitmap)
                {
                    view.wanted.insert_or_assign(slot.bitmapKey, waiting
                        ? urpdf::BitmapPriority::retainedBitmap : urpdf::BitmapPriority::displayedBase);
                }
            }
            m_pageBitmapCache.SetView(std::move(view.wanted));

            // Resolve every cache hit before dispatching even the first miss.
            const auto ready = [&](urpdf::BitmapRequest const& request)
            {
                const auto& key = request.key;
                if (!request.tile) { return baseReady(key); }
                if (waiting) { return m_pageBitmapCache.Contains(key); }
                const auto bitmap = m_pageBitmapCache.TryGetTile(key);
                if (!bitmap) { return false; }
                if (request.priority == urpdf::BitmapPriority::visibleTile)
                {
                    const auto canvas = canvases.find(key.pageIndex);
                    if (canvas != canvases.end())
                    {
#ifdef URPDF_RENDER_BENCHMARK
                        const auto start = urpdf::ViewTiming::Clock::now();
#endif
                        m_host.overlayController->Tiles().Present(canvas->second, key, *request.tile, *bitmap);
#ifdef URPDF_RENDER_BENCHMARK
                        m_benchmark.Attach(std::chrono::duration<double, std::milli>(urpdf::ViewTiming::Clock::now() - start).count());
#endif
                    }
                }
                return true;
            };
            m_queue.Dispatch(view, ready, [&](Ticket const& job, urpdf::BitmapRequest const& request)
            {
                using enum urpdf::DispatchResult;
                const auto& key = job->key;
#ifdef URPDF_RENDER_BENCHMARK
                const auto target = PlanPage(session, key.pageIndex, true, dpi);
                if (!target) { return failed; }
                const auto b = session->m_renderedPages[key.pageIndex].pdfBounds;
                const double scale = RequestedPageScale(b, key.rotation, target->rect.width, target->rect.height,
                    session->m_renderZoom, dpi, target->border);
                m_benchmark.Submit(request, session->m_renderMetrics.viewTiming.sequence,
                    visiblePixels(request), scale, target->plan.targetBucket, viewport.zoom * session->m_baseLayoutScale);
                if (request.tile && std::exchange(m_benchmark.injectFailure, false)) { return failed; }
#endif
                if (request.tile)
                {
                    const auto bounds = request.tile->renderBounds;
                    if (!m_pageBitmapCache.CanStore(key, urpdf::RasterBufferBytes(bounds))) { return noSpace; }
                    m_pendingPageBytes = 0;
                    return QueueTile(session, job, bounds) ? queued : failed;
                }
                fz_matrix transform;
                fz_irect box;
                if (!TryPageRasterBounds(session->m_renderedPages[key.pageIndex].pdfBounds, key.rotation,
                    key.renderScaleBucket, transform, box)) { return failed; }
                const auto bytes = urpdf::RasterBufferBytes({ box.x0, box.y0, box.x1, box.y1 });
                if (!m_pageBitmapCache.CanStore(key, bytes))
                {
                    return noSpace;
                }
                if (!QueueBase(session, job)) { return failed; }
                m_pendingPageBytes = bytes;
                return queued;
            });
#ifdef URPDF_RENDER_BENCHMARK
            for (auto const& r : observed)
            {
                const auto& key = r.key;
                if (r.priority == urpdf::BitmapPriority::visibleTile)
                {
                    coverage.Observe(m_host.overlayController && m_host.overlayController->Tiles().Attached(key), visiblePixels(r));
                }
                else if (r.priority == urpdf::BitmapPriority::visiblePage || r.priority == urpdf::BitmapPriority::preview)
                {
                    auto const& slot = session->m_renderedPages[key.pageIndex];
                    const auto parts = TryGetPageElementParts(m_host.pagesRepeater.TryGetElement(key.pageIndex));
                    if (!slot.Ready(key, generation) || !parts || parts->image.Source() != slot.bitmap->source)
                    {
                        ++coverage.missingPages;
                    }
                }
            }
            m_benchmark.Sample(session->m_renderMetrics, coverage, GetMemoryMetrics(), presentation,
                m_queue.Busy(), session->m_baseLayoutScale, session->m_viewState.bookView);
#endif
            // A synchronous admission failure has no worker callback to wake us.
            if (waiting && !m_queue.Busy()) { RequestTileRefresh(); }
        }
        catch (...) { m_queue.Detach(); }
    }

    bool PageRenderController::Current(std::shared_ptr<PdfDocumentSession> const& session, Ticket const& job)
    {
        if (IsClosed() || !session || !m_queue.Current(job) || m_host.workCancelled->load()
            || (m_host.isViewStatePending && m_host.isViewStatePending())
            || session->m_renderGeneration.load() != job->generation
            || !m_host.ownsDocument || !m_host.ownsDocument(session, job->key.documentId)) { return false; }
        // Eviction and reconciling the visible layers must happen in the same UI pass.
        const auto dpi = GetRasterizationScale();
        if (m_dpiRefresh.Pending() || (m_observedXamlRoot && dpi != m_lastRasterizationScale)
            || m_pendingZoomSession.lock() == session) { return false; }
        const auto page = PlanPage(session, job->key.pageIndex, true, dpi);
        return page && page->Matches(job->key);
    }

    bool PageRenderController::QueueBase(std::shared_ptr<PdfDocumentSession> const& session, Ticket const& job)
    {
        auto registration = m_host.runtime->Work().TryRegister();
        if (!registration) { return false; }
        const auto& key = job->key;
        PageRenderMetrics metrics;
        metrics.documentId = key.documentId;
        metrics.pageNumber = key.pageIndex + 1;
        metrics.generation = job->generation;
        metrics.zoom = session->m_renderZoom;
        metrics.renderScale = urpdf::RenderScaleForBucket(key.renderScaleBucket);
        metrics.renderScaleBucket = key.renderScaleBucket;
        metrics.rotation = key.rotation;
        auto& slot = session->m_renderedPages[key.pageIndex];
        auto weakSession = std::weak_ptr<PdfDocumentSession>(session);
        std::weak_ptr<bool> weakAlive = m_alive;
        auto cancelled = m_host.workCancelled;
        auto dispatcher = m_host.dispatcher;
        QueueMuPdfWork(std::move(registration),
            [session, job, cancelled, metrics, bounds = slot.pdfBounds, queued = std::chrono::steady_clock::now()]
            {
                PageRenderResult result;
                result.metrics = metrics;
                if (cancelled->load() || job->cancelled->load()) { return result; }
                urpdf::RunDocumentOperation(session->m_documentMutex, session->m_renderGeneration, metrics.generation, [&]
                {
                    if (cancelled->load() || job->cancelled->load()) { return; }
                    auto context = session->m_runtime->CloneContext();
                    const auto start = std::chrono::steady_clock::now();
                    result.metrics.queueMs = std::chrono::duration<double, std::milli>(start - queued).count();
                    result.bitmap = RenderPageToSoftwareBitmap(context.get(), session->m_doc, job->key.pageIndex,
                        bounds, metrics.renderScaleBucket, metrics.rotation, &result.metrics.copyMs);
                    result.metrics.elapsedMs = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - start).count() - result.metrics.copyMs;
                });
                result.metrics.bitmapCreated = static_cast<bool>(result.bitmap);
                if (result.bitmap)
                {
                    result.metrics.pixelWidth = result.bitmap->source.PixelWidth();
                    result.metrics.pixelHeight = result.bitmap->source.PixelHeight();
                    result.metrics.pixelCount = static_cast<std::uint64_t>(result.metrics.pixelWidth) * result.metrics.pixelHeight;
                    result.metrics.estimatedBufferBytes = result.metrics.pixelCount * 4ull;
                }
                return result;
            },
            [this, weakAlive, weakSession, cancelled, dispatcher, metrics, job]
            (std::optional<PageRenderResult> result, std::exception_ptr error)
            {
                TryPublishResult(dispatcher, cancelled,
                    [this, weakAlive, weakSession, job, metrics, result = std::move(result), error]() mutable
                    {
                        if (weakAlive.expired()) { return; }
                        CompletePageRender(weakSession.lock(), job, result ? result->metrics : metrics,
                            result ? std::move(result->bitmap) : std::nullopt, error);
                    });
            });
        if (!slot.bitmap) { slot.state = PageRenderState::loading; }
        return true;
    }

    bool PageRenderController::QueueTile(std::shared_ptr<PdfDocumentSession> const& session,
        Ticket const& job, urpdf::PixmapBounds bounds)
    {
        std::weak_ptr<bool> weakAlive = m_alive;
        auto weakSession = std::weak_ptr<PdfDocumentSession>(session);
        return QueuePageTileRender(session, job, m_host.workCancelled, m_pageBitmapCache, bounds,
            [this, weakAlive, weakSession, job, dispatcher = m_host.dispatcher, cancelled = m_host.workCancelled]
            (std::optional<SoftwareTileBitmap> result, std::exception_ptr error)
            {
                TryPublishResult(dispatcher, cancelled,
                    [this, weakAlive, weakSession, job, bitmap = std::move(result).value_or(SoftwareTileBitmap{}), error]() mutable
                    {
                        if (weakAlive.expired()) { return; }
                        CompleteTile(weakSession.lock(), job, bitmap, error);
                    });
            });
    }

    void PageRenderController::CompleteTile(std::shared_ptr<PdfDocumentSession> const& session,
        Ticket const& job, SoftwareTileBitmap& bitmap, std::exception_ptr error)
    {
#ifdef URPDF_RENDER_BENCHMARK
        const auto copyStart = std::chrono::steady_clock::now();
#endif
        using enum urpdf::RenderCompletion;
        auto outcome = job->cancelled->load() ? cancelled : stale;
        try
        {
            if (Current(session, job))
            {
                outcome = failed;
                if (!error && bitmap.source && bitmap.reservation && bitmap.reservation->key == job->key)
                {
                    imaging::WriteableBitmap writeable(bitmap.source.PixelWidth(), bitmap.source.PixelHeight());
                    bitmap.source.CopyToBuffer(writeable.PixelBuffer());
                    writeable.Invalidate();
                    outcome = m_pageBitmapCache.StoreTile(job->key, { writeable, bitmap.bounds }) ? applied : rejected;
                }
            }
        }
        catch (...) { outcome = failed; }
#ifdef URPDF_RENDER_BENCHMARK
        if (session)
        {
            PageRenderMetrics metrics;
            metrics.queueMs = bitmap.queueMs;
            metrics.elapsedMs = bitmap.renderMs;
            metrics.copyMs = bitmap.copyMs + std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - copyStart).count();
            metrics.recordedList = bitmap.recordedList;
            metrics.pixelWidth = bitmap.bounds.x1 - bitmap.bounds.x0;
            metrics.pixelHeight = bitmap.bounds.y1 - bitmap.bounds.y0;
            metrics.pixelCount = static_cast<std::uint64_t>(metrics.pixelWidth) * metrics.pixelHeight;
            metrics.status = outcome == applied ? PageRenderOutcome::applied :
                outcome == failed ? PageRenderOutcome::error : PageRenderOutcome::discarded;
            m_benchmark.Job(session->m_renderMetrics, job->key, metrics);
        }
#endif
        bitmap = {};
        m_queue.Finish(job, outcome);
        RenderVisiblePagesAsync();
    }

    void PageRenderController::CompletePageRender(std::shared_ptr<PdfDocumentSession> const& session, Ticket const& job,
        PageRenderMetrics metrics, std::optional<SoftwarePageBitmap> bitmap, std::exception_ptr error)
    {
        using enum urpdf::RenderCompletion;
        m_pendingPageBytes = 0;
        auto outcome = job->cancelled->load() ? cancelled : stale;
        metrics.status = PageRenderOutcome::discarded;
        try
        {
            if (Current(session, job))
            {
                outcome = failed;
                if (!error && bitmap)
                {
                    const auto copyStart = std::chrono::steady_clock::now();
                    imaging::WriteableBitmap writeable(bitmap->source.PixelWidth(), bitmap->source.PixelHeight());
                    bitmap->source.CopyToBuffer(writeable.PixelBuffer());
                    writeable.Invalidate();
                    const PageBitmap pageBitmap{ writeable, bitmap->geometry };
                    metrics.copyMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - copyStart).count();
                    const auto evictions = m_pageBitmapCache.GetMetrics().evictions;
                    if (m_pageBitmapCache.StoreBitmap(job->key, pageBitmap))
                    {
                        // A higher-priority base may evict detail tiles of another page.
                        // Detach them in this UI pass, even if the next view is debounced.
                        if (m_host.overlayController && m_pageBitmapCache.GetMetrics().evictions != evictions)
                        {
                            m_host.overlayController->Tiles().ReleaseEvicted(m_pageBitmapCache);
                        }
                        if (job->key.kind != urpdf::PageBitmapKind::preview || !m_tileSwap.Waiting())
                        {
                            ApplyPageBitmap(session, job->key, pageBitmap);
                        }
                        outcome = applied;
                        metrics.status = PageRenderOutcome::applied;
                    }
                    else
                    {
                        // Keep the previous image. A blocked preview ends the swap
                        // through the normal partial path and retries after unpinning.
                        outcome = rejected;
                    }
                }
            }
        }
        catch (...) { outcome = failed; }
        bitmap.reset();
        m_queue.Finish(job, outcome);
        if (session && m_host.ownsDocument && m_host.ownsDocument(session, job->key.documentId))
        {
            if (outcome == failed && static_cast<std::size_t>(job->key.pageIndex) < session->m_renderedPages.size())
            {
                metrics.status = PageRenderOutcome::error;
                auto& slot = session->m_renderedPages[job->key.pageIndex];
                if (!slot.bitmap) { slot.state = PageRenderState::error; }
            }
#ifdef URPDF_RENDER_BENCHMARK
            m_benchmark.Job(session->m_renderMetrics, job->key, metrics);
#endif
            RecordPageRenderMetrics(session, metrics);
        }
        RenderVisiblePagesAsync();
    }

    void PageRenderController::TryRecordFirstVisiblePage(std::shared_ptr<PdfDocumentSession> const& session)
    {
        auto& metrics = session->m_renderMetrics;
        if (!metrics.openStartedAt || metrics.firstPageAttachedMs) { return; }

        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (activeSession != session) { return; }

        auto scrollViewer = m_host.pdfScrollViewer;
        const double zoom = scrollViewer.ZoomFactor();
        const double viewportWidth = scrollViewer.ViewportWidth();
        const double viewportHeight = scrollViewer.ViewportHeight();
        if (!std::isfinite(zoom) || zoom <= 0.0 || !std::isfinite(viewportWidth) || viewportWidth <= 0.0 || !std::isfinite(viewportHeight) || viewportHeight <= 0.0) { return; }

        auto repeaterOffset = m_host.pagesRepeater.ActualOffset();
        const double viewportLeft = scrollViewer.HorizontalOffset() / zoom - repeaterOffset.x;
        const double viewportTop = scrollViewer.VerticalOffset() / zoom - repeaterOffset.y;
        const double viewportRight = viewportLeft + viewportWidth / zoom;
        const double viewportBottom = viewportTop + viewportHeight / zoom;

        auto const& pageRects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout)->PageRects();
        const std::size_t knownPages = (std::min)(pageRects.size(), session->m_renderedPages.size());
        for (std::size_t i = 0; i < knownPages; ++i)
        {
            auto const& rect = pageRects[i];
            if (rect.Y >= viewportBottom) { break; }
            if (rect.Y + rect.Height <= viewportTop || rect.X + rect.Width <= viewportLeft || rect.X >= viewportRight) { continue; }

            auto const& slot = session->m_renderedPages[i];
            if (slot.state != PageRenderState::ready || !slot.bitmap || !slot.bitmap->source || slot.generation != session->m_renderGeneration.load(std::memory_order_acquire)) { continue; }

            const auto parts = TryGetPageElementParts(m_host.pagesRepeater.TryGetElement(static_cast<int32_t>(i)));
            if (!parts || parts->image.Source() != slot.bitmap->source) { continue; }

            metrics.firstPageAttachedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - *metrics.openStartedAt).count();
            metrics.firstVisiblePageIndex = static_cast<int32_t>(i);
            return;
        }
    }

    void PageRenderController::UpdateRenderZoom(std::shared_ptr<PdfDocumentSession> const& session, double zoom, bool isIntermediate)
    {
        const bool zoomChanged = session->m_viewState.zoom != zoom;
        // An intermediate layout notification can also come from ChangeView itself.
        if (zoomChanged) { NotifyNavigation(); }
#ifdef URPDF_RENDER_BENCHMARK
        if (zoomChanged) { m_benchmark.Changed(); }
#endif
        session->m_viewState.zoom = zoom;
        if (m_host.overlayController) { m_host.overlayController->RefreshRealizedPageOverlays(); }
        auto pendingSession = m_pendingZoomSession.lock();
        if (zoom == session->m_renderZoom)
        {
            if (pendingSession == session)
            {
                CancelPendingZoomRender();
            }
            return;
        }

        if (zoomChanged || pendingSession != session)
        {
            m_pendingZoomSession = session;
            m_zoomIsIntermediate = isIntermediate;
            m_zoomDebounceElapsed = false;
            if (m_zoomRenderTimer)
            {
                m_zoomRenderTimer.Stop();
                m_zoomRenderTimer.Start();
            }
        }
        else if (pendingSession == session)
        {
            m_zoomIsIntermediate = isIntermediate;
            ApplyPendingRenderZoom();
        }
    }

    void PageRenderController::ApplyPendingRenderZoom()
    {
        if (!m_zoomDebounceElapsed || m_zoomIsIntermediate) { return; }

        auto session = m_pendingZoomSession.lock();
        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        CancelPendingZoomRender();
        if ((m_host.isOpeningDocument && m_host.isOpeningDocument()) || !session || activeSession != session) { return; }

        session->m_renderZoom = session->m_viewState.zoom;
        RenderVisiblePagesAsync();
    }

    void PageRenderController::CancelPendingZoomRender()
    {
        if (m_zoomRenderTimer)
        {
            m_zoomRenderTimer.Stop();
        }
        m_pendingZoomSession.reset();
        m_zoomIsIntermediate = false;
        m_zoomDebounceElapsed = false;
    }

    void PageRenderController::CancelPendingZoomRenderFor(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (m_pendingZoomSession.lock() == session)
        {
            CancelPendingZoomRender();
        }
    }
}
