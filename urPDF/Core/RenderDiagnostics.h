#pragma once

#include "PageRenderView.h"
#include "RenderCoverage.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

namespace urpdf
{
    // Durations are milliseconds. Viewport coordinates are DIPs. Scales are
    // raster pixels per PDF point. The effective zoom includes layout scaling.
    enum class PageRenderOutcome
    {
        applied,
        discarded,
        error
    };

    struct RenderJobResult
    {
        double queueMs{}, renderMs{}, copyMs{};
        bool recordedList{}, bitmapCreated{};
        std::int32_t pixelWidth{}, pixelHeight{};
        std::uint64_t pixelCount{};
        PageRenderOutcome status{ PageRenderOutcome::discarded };
    };

    struct PageRenderMetrics : RenderJobResult
    {
        PageBitmapKind kind{};
        double requestedScale{}, canonicalScale{}, renderScale{}, dpi{}, zoom{}, effectiveZoom{};
        double viewportWidth{}, viewportHeight{}, outsidePixels{};
        int prefetch{}, overlap{}, rotation{}, renderScaleBucket{};
        TileSize tileSize{};
        unsigned view{};
        std::uint64_t generation{}, documentId{}, estimatedBufferBytes{};
        std::int32_t pageNumber{};
    };

    struct DocumentRenderMetrics
    {
        ViewTiming viewTiming;
        RenderCoverage coverage;
        std::uint64_t slotReuses{};
        std::uint64_t tilesRendered{}, listsRecorded{}, partialSwaps{};
        double outsideTilePixels{};
        std::optional<std::chrono::steady_clock::time_point> openStartedAt;
        std::optional<double> firstPageAttachedMs;
        std::optional<int32_t> firstVisiblePageIndex;
        std::optional<PageRenderMetrics> lastRenderAttempt;
        double totalRenderMs{ 0.0 };
        std::uint64_t appliedRenderCount{ 0 };
        std::uint64_t discardedRenderCount{ 0 };
        std::uint64_t failedRenderCount{ 0 };
    };

    // UI thread, one in-flight request per controller. Workers only receive a
    // timing flag. Turning collection off invalidates any pending measurement.
    class RenderDiagnostics
    {
        using Clock = ViewTiming::Clock;
        bool enabled{};
        std::optional<PageBitmapCacheKey> pending;
        PageRenderMetrics submission;
        double submittedPixels{};
        Clock::time_point changed{};

    public:
        std::optional<ViewportGeometry> previous;
        double previousDpi{}, effectiveZoom{};
        PageTileOptions grid;
        std::uint64_t document{}, generation{};
        int rotation{};

        bool Enabled() const noexcept { return enabled; }
        void Enable(bool value) noexcept
        {
            if (enabled == value) { return; }
            *this = {};
            enabled = value;
        }

        Clock::time_point Start() const noexcept { return enabled ? Clock::now() : Clock::time_point{}; }
        double Elapsed(Clock::time_point start) const noexcept
        {
            return enabled ? std::chrono::duration<double, std::milli>(Clock::now() - start).count() : 0;
        }

        void Changed() { if (enabled) { changed = Clock::now(); } }

        void Begin(DocumentRenderMetrics& metrics, std::uint64_t id, std::uint64_t gen, int angle,
            ViewportGeometry const& v, double dpi, double base, PageTileOptions options, Clock::time_point now)
        {
            if (!enabled) { return; }
            effectiveZoom = v.zoom * base;
            grid = options;
            const bool same = previous && document == id && generation == gen && rotation == angle;
            if (same && previous->offsetX == v.offsetX && previous->offsetY == v.offsetY &&
                previous->width == v.width && previous->height == v.height && previous->zoom == v.zoom &&
                previous->contentX == v.contentX && previous->contentY == v.contentY && previousDpi == dpi) { return; }
            auto& timing = metrics.viewTiming;
            auto start = now;
            if (!timing.sequence) { start = metrics.openStartedAt.value_or(start); }
            else if (same && (previous->zoom != v.zoom || previousDpi != dpi) && changed > timing.start) { start = changed; }
            if (!same || previous->zoom != v.zoom || previousDpi != dpi) { swapStart = {}; }
            timing.Begin(start);
            changed = {};
            previous = v;
            previousDpi = dpi;
            document = id;
            generation = gen;
            rotation = angle;
        }

        Clock::time_point swapStart{};
        double swapMs{ -1 };
        double attachMs{};

        void Submit(PageBitmapCacheKey const& key, unsigned sequence, double pixels, double requested, int target)
        {
            if (!enabled || !previous) { return; }
            pending = key;
            submittedPixels = pixels;
            submission = {};
            submission.view = sequence;
            submission.generation = generation;
            submission.zoom = previous->zoom;
            submission.effectiveZoom = effectiveZoom;
            submission.requestedScale = requested;
            submission.canonicalScale = RenderScaleForBucket(target);
            submission.dpi = previousDpi * 96;
            submission.viewportWidth = previous->width;
            submission.viewportHeight = previous->height;
            submission.tileSize = grid.size;
            submission.prefetch = grid.prefetch;
            submission.overlap = grid.overlap;
        }

        bool Finish(DocumentRenderMetrics& doc, PageBitmapCacheKey const& key, RenderJobResult const& result)
        {
            if (result.status == PageRenderOutcome::applied) { ++doc.appliedRenderCount; }
            else if (result.status == PageRenderOutcome::error) { ++doc.failedRenderCount; }
            else { ++doc.discardedRenderCount; }
            if (key.kind == PageBitmapKind::tile)
            {
                doc.tilesRendered += result.pixelCount > 0;
                doc.listsRecorded += result.recordedList;
            }
            if (!enabled || pending != key) { return false; }
            pending.reset();
            auto& m = submission;
            m.kind = key.kind;
            m.documentId = key.documentId;
            m.pageNumber = key.pageIndex + 1;
            m.rotation = key.rotation;
            m.renderScaleBucket = key.renderScaleBucket;
            m.renderScale = RenderScaleForBucket(key.renderScaleBucket);
            static_cast<RenderJobResult&>(m) = result;
            m.estimatedBufferBytes = m.pixelCount * BitmapBytesPerPixel;
            if (key.kind == PageBitmapKind::tile)
            {
                m.outsidePixels = (std::max)(0.0, static_cast<double>(m.pixelCount) - submittedPixels);
                doc.outsideTilePixels += m.outsidePixels;
            }
            doc.totalRenderMs += m.renderMs;
            doc.lastRenderAttempt = m;
            return true;
        }

        void Sample(DocumentRenderMetrics& doc, RenderCoverage coverage, TilePresentation swap, Clock::time_point now)
        {
            doc.partialSwaps += swap == TilePresentation::partial;
            if (!enabled || !previous) { return; }
            doc.coverage = coverage;
            doc.viewTiming.Sample(coverage, now);
            if (swap == TilePresentation::waiting && swapStart == Clock::time_point{}) { swapStart = doc.viewTiming.start; }
            swapMs = -1;
            if (swap == TilePresentation::complete || swap == TilePresentation::partial)
            {
                auto start = swapStart == Clock::time_point{} ? doc.viewTiming.start : swapStart;
                swapMs = std::chrono::duration<double, std::milli>(now - start).count();
                swapStart = {};
            }
        }
    };
}
