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

// Standard C++
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <utility>

// Windows SDK / WinRT
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <psapi.h>

namespace imaging = winrt::Microsoft::UI::Xaml::Media::Imaging;

namespace
{
    constexpr int PrefetchPageCount = 2;
    constexpr int SlotRetainMarginPages = 3;
    constexpr auto ZoomRenderDebounce = std::chrono::milliseconds(200);
    constexpr auto DpiRenderDebounce = std::chrono::milliseconds(200);

    struct PageRenderResult
    {
        std::optional<winrt::urPDF::implementation::SoftwarePageBitmap> bitmap;
        winrt::urPDF::implementation::PageRenderMetrics metrics;
        bool rendered{ false };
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
        try { DetachDpiObserver(); } catch (...) {}
        try { CancelPendingZoomRender(); } catch (...) {}
        m_dpiRenderTimer = nullptr;
        m_zoomRenderTimer = nullptr;
        m_pageBitmapCache.Clear();
        m_host.overlayController = nullptr;
        m_host.runtime.reset();
        m_host.workCancelled.reset();
    }

    void PageRenderController::ClearDocumentCache(std::uint64_t documentId)
    {
        m_pageBitmapCache.ClearDocumentEntries(documentId);
    }

    RenderMemoryMetrics PageRenderController::GetMemoryMetrics() const
    {
        RenderMemoryMetrics result;
        result.cache = m_pageBitmapCache.GetMetrics();
        result.pendingPageBytes = m_pendingPageBytes;
        result.pendingTileBytes = m_pageBitmapCache.PendingTileBytes();
        if (auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr)
        {
            result.displayListCount = session->m_tilePages.RecordedCount();
        }
        PROCESS_MEMORY_COUNTERS_EX counters{};
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
        {
            result.workingSetBytes = counters.WorkingSetSize;
            result.privateBytes = counters.PrivateUsage;
        }
        return result;
    }

    std::vector<PageRenderRequest> PageRenderController::BuildRenderQueue(int32_t pageCount, PageViewRange& viewRange)
    {
        std::vector<PageRenderRequest> renderQueue;
        viewRange = PageViewRange{};
        if (pageCount <= 0)
        {
            return renderQueue;
        }

        auto const& pageRects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout)->PageRects();
        const int32_t knownPages = (std::min)(pageCount, static_cast<int32_t>(pageRects.size()));

        auto scrollViewer = m_host.pdfScrollViewer;
        const double zoom = (std::max)(0.01, static_cast<double>(scrollViewer.ZoomFactor()));
        const double repeaterTop = m_host.pagesRepeater.ActualOffset().y;
        const double viewportTop = scrollViewer.VerticalOffset() / zoom - repeaterTop;
        const double viewportBottom = (scrollViewer.VerticalOffset() + scrollViewer.ViewportHeight()) / zoom - repeaterTop;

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
            renderQueue.push_back(PageRenderRequest{ i, PageRenderPriority::visible, i - firstVisible });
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
        session->m_tilePages.Retain(range.firstVisible, range.lastVisible);
        const auto rotation = NormalizeRotation(session->m_viewState.rotation);
        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        const bool isCurrentTab = activeSession == session;

        const int32_t slotCount = static_cast<int32_t>(session->m_renderedPages.size());
        for (int32_t i = 0; i < slotCount; ++i)
        {
            auto& slot = session->m_renderedPages[i];
            if (i >= range.firstVisible && i <= range.lastVisible) { continue; }
            // A retained slot must not keep an evicted offscreen image alive.
            if (i >= range.keepFirst && i <= range.keepLast
                && (!slot.bitmap || m_pageBitmapCache.Contains({ session->m_documentId, i, rotation, slot.renderScaleBucket })))
            {
                continue;
            }
            if (!slot.bitmap && slot.state != PageRenderState::error)
            {
                continue;
            }

            slot.bitmap.reset();
            slot.state = PageRenderState::unloaded;
            slot.renderScaleBucket = 0;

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
        const int rotation = NormalizeRotation(session->m_viewState.rotation);

        for (int32_t i = first; i <= last; ++i)
        {
            const int renderScaleBucket = GetPageRenderScaleBucket(session, i);
            if (renderScaleBucket == 0) { continue; }
            auto& slot = session->m_renderedPages[i];
            if (slot.bitmap)
            {
                if (slot.state == PageRenderState::ready && slot.renderScaleBucket == renderScaleBucket)
                {
                    ++session->m_slotBitmapReuses;
                }
                continue;
            }

            if (auto cachedBitmap = m_pageBitmapCache.TryGetBitmap(PageBitmapCacheKey{ session->m_documentId, i, rotation, renderScaleBucket }))
            {
                ApplyPageBitmap(session, i, *cachedBitmap, renderScaleBucket);
            }
        }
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

        RequestDpiRefresh();
    }

    void PageRenderController::DetachDpiObserver()
    {
        m_xamlRootChangedRevoker.revoke();
        m_observedXamlRoot = nullptr;
        if (m_dpiRenderTimer) { m_dpiRenderTimer.Stop(); }
        m_dpiRefreshPending = false;
    }

    void PageRenderController::RequestDpiRefresh()
    {
        if (IsClosed() || !m_observedXamlRoot) { return; }
        m_dpiRefreshPending = true;
        if (m_dpiRenderTimer)
        {
            m_dpiRenderTimer.Stop();
            m_dpiRenderTimer.Start();
        }
    }

    void PageRenderController::RequestDpiRefreshIfPending()
    {
        if (m_dpiRefreshPending) { RequestDpiRefresh(); }
    }

    void PageRenderController::ApplyPendingDpiRefresh()
    {
        if (IsClosed() || !m_observedXamlRoot || !m_dpiRefreshPending) { return; }
        if ((m_host.isOpeningDocument && m_host.isOpeningDocument())
            || (m_host.isViewStatePending && m_host.isViewStatePending()))
        {
            return;
        }

        m_dpiRefreshPending = false;
        m_host.pdfScrollViewer.UpdateLayout();
        if (m_host.overlayController) { m_host.overlayController->RefreshRealizedPageOverlays(); }
        RenderVisiblePagesAsync();
    }

    double PageRenderController::GetRasterizationScale()
    {
        auto root = m_host.pdfScrollViewer ? m_host.pdfScrollViewer.XamlRoot() : nullptr;
        const double scale = root ? root.RasterizationScale() : 1.0;
        return std::isfinite(scale) && scale > 0.0 ? scale : 1.0;
    }

    int PageRenderController::GetPageRenderScaleBucket(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
    {
        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        const int layoutRotation = m_host.layoutRotation ? m_host.layoutRotation() : 0;
        if (activeSession != session || layoutRotation != NormalizeRotation(session->m_viewState.rotation)
            || pageIndex < 0 || static_cast<std::size_t>(pageIndex) >= session->m_renderedPages.size())
        {
            return 0;
        }

        auto const& rects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout)->PageRects();
        if (static_cast<std::size_t>(pageIndex) >= rects.size()) { return 0; }
        auto const& rect = rects[pageIndex];
        auto const& bounds = session->m_renderedPages[pageIndex].pdfBounds;
        return LimitedPageRenderScaleBucket(bounds, session->m_viewState.rotation,
            urpdf::PageRenderScale(std::abs(static_cast<double>(bounds.x1) - bounds.x0),
                std::abs(static_cast<double>(bounds.y1) - bounds.y0),
                session->m_viewState.rotation, rect.Width, rect.Height, session->m_renderZoom, GetRasterizationScale()));
    }

    bool PageRenderController::ApplyPageBitmap(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex,
        PageBitmap const& bitmap, int renderScaleBucket)
    {
        if (IsClosed() || renderScaleBucket <= 0 || GetPageRenderScaleBucket(session, pageIndex) != renderScaleBucket)
        {
            return false;
        }
        if (pageIndex < 0 || static_cast<std::size_t>(pageIndex) >= session->m_renderedPages.size())
        {
            return false;
        }

        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (activeSession != session)
        {
            return false;
        }

        auto& slot = session->m_renderedPages[pageIndex];
        slot.bitmap = bitmap;
        slot.state = PageRenderState::ready;
        slot.renderScaleBucket = renderScaleBucket;
        slot.generation = session->m_renderGeneration.load(std::memory_order_acquire);

        if (m_host.overlayController)
        {
            if (auto element = m_host.pagesRepeater.TryGetElement(pageIndex))
            {
                m_host.overlayController->ConfigurePageElement(element, static_cast<std::size_t>(pageIndex));
            }
        }
        return true;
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

    void PageRenderController::RenderVisiblePagesAsync()
    {
        try
        {
            if (IsClosed() || (m_host.isOpeningDocument && m_host.isOpeningDocument())
                || !m_host.workCancelled || m_host.workCancelled->load(std::memory_order_acquire)
                || !m_host.runtime)
            {
                return;
            }
            if (m_pendingPageBytes)
            {
                return;
            }
            auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
            if (!session) { return; }
            const auto generation = session->m_renderGeneration.load(std::memory_order_acquire);
            const int rotation = NormalizeRotation(session->m_viewState.rotation);
            PageViewRange viewRange;
            const auto renderQueue = BuildRenderQueue(session->m_pagecount, viewRange);
            session->m_retainedPageFirst = viewRange.keepFirst;
            session->m_retainedPageLast = viewRange.keepLast;
            ReleaseSlotsOutsideRange(session, viewRange);
            urpdf::BitmapView view;
            for (auto const& request : renderQueue)
            {
                const int bucket = GetPageRenderScaleBucket(session, request.pageIndex);
                if (!bucket) { continue; }
                const PageBitmapCacheKey key{ session->m_documentId, request.pageIndex, rotation, bucket };
                view.emplace(key, request.priority == PageRenderPriority::visible
                    ? urpdf::VisibleBitmapPriority(key) : urpdf::BitmapPriority::prefetch);
            }
            m_pageBitmapCache.SetView(std::move(view));

            for (auto const& request : renderQueue)
            {
                const int32_t pageIndex = request.pageIndex;
                if (pageIndex < 0 || static_cast<std::size_t>(pageIndex) >= session->m_renderedPages.size()) { continue; }
                const int bucket = GetPageRenderScaleBucket(session, pageIndex);
                if (bucket == 0) { continue; }
                auto& slot = session->m_renderedPages[pageIndex];
                if (slot.generation == generation && slot.renderScaleBucket == bucket
                    && ((slot.state == PageRenderState::ready && slot.bitmap) || slot.state == PageRenderState::error))
                {
                    if (slot.state == PageRenderState::ready && slot.bitmap) { ++session->m_slotBitmapReuses; }
                    continue;
                }
                const PageBitmapCacheKey key{ session->m_documentId, pageIndex, rotation, bucket };
                if (auto cached = m_pageBitmapCache.TryGetBitmap(key))
                {
                    ApplyPageBitmap(session, pageIndex, *cached, bucket);
                    continue;
                }
                if (slot.IsRequestInFlight(generation, bucket, rotation)) { continue; }
                fz_matrix transform;
                fz_irect box;
                if (!TryPageRasterBounds(slot.pdfBounds, rotation, bucket, transform, box)) { continue; }
                const auto bytes = urpdf::RasterBufferBytes({ box.x0, box.y0, box.x1, box.y1 });
                if (request.priority == PageRenderPriority::prefetch && !m_pageBitmapCache.CanStore(key, bytes)) { continue; }
                auto registration = m_host.runtime->Work().TryRegister();
                if (!registration) { return; }
                PageRenderMetrics metrics;
                metrics.documentId = session->m_documentId;
                metrics.pageNumber = pageIndex + 1;
                metrics.generation = generation;
                metrics.zoom = session->m_renderZoom;
                metrics.renderScale = urpdf::RenderScaleForBucket(bucket);
                metrics.renderScaleBucket = bucket;
                metrics.rotation = rotation;
                if (!slot.bitmap) { slot.state = PageRenderState::loading; }
                slot.requestInFlight = true;
                slot.requestGeneration = generation;
                slot.requestRenderScaleBucket = bucket;
                slot.requestRotation = rotation;
                m_pendingPageBytes = bytes;
                auto weakSession = std::weak_ptr<PdfDocumentSession>(session);
                std::weak_ptr<bool> weakAlive = m_alive;
                try
                {
                    auto context = session->m_runtime->CloneContext();
                    const auto bounds = slot.pdfBounds;
                    auto cancelled = m_host.workCancelled;
                    auto dispatcher = m_host.dispatcher;
                    QueueMuPdfWork(std::move(registration),
                        [session = std::move(session), context = std::move(context), cancelled, metrics, bounds, pageIndex]() mutable
                        {
                            PageRenderResult result;
                            result.metrics = metrics;
                            if (cancelled->load(std::memory_order_acquire)) { return result; }
                            urpdf::RunDocumentOperation(session->m_documentMutex, session->m_renderGeneration, metrics.generation, [&]
                                {
                                    if (cancelled->load(std::memory_order_acquire)) { return; }
                                    const auto start = std::chrono::steady_clock::now();
                                    result.bitmap = RenderPageToSoftwareBitmap(context.get(), session->m_doc, pageIndex,
                                        bounds, metrics.renderScaleBucket, metrics.rotation);
                                    result.metrics.elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                                    result.rendered = true;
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
                        [this, weakAlive, weakSession, cancelled, dispatcher, metrics]
                        (std::optional<PageRenderResult> result, std::exception_ptr error)
                        {
                            PageRenderResult completed;
                            completed.metrics = metrics;
                            if (result) { completed = std::move(*result); }
                            TryPublishResult(dispatcher, cancelled,
                                [this, weakAlive, weakSession, cancelled, completed = std::move(completed), error]
                                {
                                    if (weakAlive.expired() || cancelled->load(std::memory_order_acquire)) { return; }
                                    CompletePageRender(weakSession, completed.metrics, completed.bitmap, completed.rendered, error);
                                });
                        });
                }
                catch (...)
                {
                    CompletePageRender(weakSession, metrics, std::nullopt, false, std::current_exception(), false);
                }
                return;
            }
        }
        catch (...)
        {
            m_pendingPageBytes = 0;
        }
    }

    void PageRenderController::CompletePageRender(std::weak_ptr<PdfDocumentSession> const& weakSession, PageRenderMetrics metrics,
        std::optional<SoftwarePageBitmap> const& bitmap, bool rendered, std::exception_ptr error, bool scheduleNext)
    {
        try
        {
            m_pendingPageBytes = 0;
            if (IsClosed()) { return; }
            auto session = weakSession.lock();
            const bool belongsToWindow = session && m_host.ownsDocument && m_host.ownsDocument(session, session->m_documentId);
            if (belongsToWindow && metrics.pageNumber > 0
                && static_cast<std::size_t>(metrics.pageNumber - 1) < session->m_renderedPages.size())
            {
                const int pageIndex = metrics.pageNumber - 1;
                auto& slot = session->m_renderedPages[pageIndex];
                if (slot.IsRequestInFlight(metrics.generation, metrics.renderScaleBucket, metrics.rotation))
                {
                    slot.requestInFlight = false;
                }
                const bool current = session->m_renderGeneration.load(std::memory_order_acquire) == metrics.generation
                    && NormalizeRotation(session->m_viewState.rotation) == metrics.rotation
                    && GetPageRenderScaleBucket(session, pageIndex) == metrics.renderScaleBucket;
                metrics.status = PageRenderOutcome::discarded;
                if (current)
                {
                    try
                    {
                        if (error) { std::rethrow_exception(error); }
                        if (rendered && bitmap)
                        {
                            imaging::WriteableBitmap writeable(bitmap->source.PixelWidth(), bitmap->source.PixelHeight());
                            bitmap->source.CopyToBuffer(writeable.PixelBuffer());
                            writeable.Invalidate();
                            const PageBitmap pageBitmap{ writeable, bitmap->geometry };
                            m_pageBitmapCache.StoreBitmap(PageBitmapCacheKey{ session->m_documentId, pageIndex,
                                metrics.rotation, metrics.renderScaleBucket }, pageBitmap);
                            metrics.status = ApplyPageBitmap(session, pageIndex, pageBitmap, metrics.renderScaleBucket)
                                ? PageRenderOutcome::applied : PageRenderOutcome::discarded;
                        }
                        else if (rendered)
                        {
                            metrics.status = PageRenderOutcome::error;
                        }
                    }
                    catch (...)
                    {
                        metrics.status = PageRenderOutcome::error;
                    }
                    if (metrics.status == PageRenderOutcome::error)
                    {
                        slot.generation = metrics.generation;
                        slot.renderScaleBucket = metrics.renderScaleBucket;
                        slot.state = PageRenderState::error;
                    }
                }
                RecordPageRenderMetrics(session, metrics);
            }
            if (scheduleNext) { RenderVisiblePagesAsync(); }
        }
        catch (...)
        {
            m_pendingPageBytes = 0;
        }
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
