#pragma once

// Compiled only in the opt-in, unpackaged measurement build. No path, text
// or other document content is written to the trace.
#include "Core/PageRenderView.h"
#include "Rendering/PageRenderTypes.h"

#include <filesystem>
#include <fstream>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace winrt::urPDF::implementation
{
    class RenderBenchmark
    {
        using Clock = std::chrono::steady_clock;
        using Millis = std::chrono::duration<double, std::milli>;
        using Composition = winrt::Microsoft::UI::Xaml::Media::CompositionTarget;
        std::ofstream views, jobs, frames;
        winrt::event_token token{};
        Clock::time_point origin{ Clock::now() };
        urpdf::TileSize size{ 512, 512 };
        bool adaptive{};
        int margin{ 1 }, overlap{};
        unsigned submittedView{};
        double submittedPixels{};
        PageRenderMetrics pending;
        std::optional<urpdf::ViewportGeometry> previous;
        double previousDpi{};
        std::uint64_t document{}, generation{};
        int rotation{};
        double attachMs{};
        Clock::time_point changed{};
        Clock::time_point swapStart{};

        static int Option(const wchar_t* name, int fallback)
        {
            wchar_t value[32]{};
            const auto length = GetEnvironmentVariableW(name, value, 32);
            return length && length < 32 ? _wtoi(value) : fallback;
        }

        double Time() const { return Millis(Clock::now() - origin).count(); }

    public:
        std::uint64_t threshold{ urpdf::MaxBitmapPixels }, preview{ urpdf::MaxPreviewPixels };
        bool injectFailure{};
        std::size_t budget{ urpdf::BitmapCacheBudget };

        RenderBenchmark()
        {
            wchar_t path[MAX_PATH]{};
            const auto length = GetEnvironmentVariableW(L"URPDF_BENCH_DIR", path, MAX_PATH);
            if (!length || length >= MAX_PATH) { return; }
            const std::filesystem::path dir(path);
            views.open(dir / L"views.csv");
            jobs.open(dir / L"jobs.csv");
            frames.open(dir / L"frames.csv");
            if (!views || !jobs || !frames) { return; }
            size = { Option(L"URPDF_BENCH_WIDTH", 512), Option(L"URPDF_BENCH_HEIGHT", 512) };
            if (!size.IsValid(1) || size.width < 256 || size.height < 256) { size = { 512, 512 }; }
            margin = Option(L"URPDF_BENCH_RING", 1) == 1;
            overlap = Option(L"URPDF_BENCH_OVERLAP", 0) == 1;
            adaptive = Option(L"URPDF_BENCH_ADAPTIVE", 0) == 1;
            if (Option(L"URPDF_BENCH_PREVIEW", 4) == 2) { preview /= 2; }
            if (Option(L"URPDF_BENCH_THRESHOLD", 16) == 8) { threshold /= 2; }
            if (Option(L"URPDF_BENCH_PRESSURE", 0)) { budget = 20ull << 20; }
            injectFailure = Option(L"URPDF_BENCH_FAIL", 0) == 1;
            views << "ms,view,doc,rotation,dpi,zoom,w,h,x,y,tileW,tileH,ring,overlap,pages,missingPages,tiles,missingTiles,missingPixels,firstPage,firstTile,complete,interrupted,swap,attachMs,cache,peak,hits,misses,evictions,rejected,pendingPage,pendingTile,lists,active,pool,ws,private,busy,book,partialSwaps,baseScale,scrollW,scrollH,swapMs,uncachedSlotBytes,uncachedTileBytes\n";
            jobs << "ms,view,doc,page,kind,rotation,zoom,dpi,request,canonical,actual,col,row,w,h,queueMs,renderMs,copyMs,list,outsidePixels,status\n";
            frames << "ms\n";
            token = Composition::Rendering([this](auto const&, auto const&) { frames << Time() << '\n'; });
        }

        ~RenderBenchmark()
        {
            if (token.value) { Composition::Rendering(token); }
        }

        urpdf::PageTileOptions Options() const { return { size, margin, overlap }; }
        void Changed() { changed = Clock::now(); }

        void Begin(DocumentRenderMetrics& metrics, std::uint64_t id, std::uint64_t gen, int angle,
            urpdf::ViewportGeometry const& v, double dpi)
        {
            const bool same = previous && document == id && generation == gen && rotation == angle;
            if (same && previous->offsetX == v.offsetX && previous->offsetY == v.offsetY &&
                previous->width == v.width && previous->height == v.height && previous->zoom == v.zoom &&
                previous->contentX == v.contentX && previous->contentY == v.contentY && previousDpi == dpi) { return; }
            if (adaptive)
            {
                const double factor = dpi * urpdf::RenderSupersampling;
                size = urpdf::CompareTileSizes(v.width * factor, v.height * factor, size);
            }
            auto& timing = metrics.viewTiming;
            auto start = Clock::now();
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

        void Submit(urpdf::BitmapRequest const& request, unsigned sequence, double pixels,
            double requested, int target, double effectiveZoom)
        {
            submittedView = sequence;
            submittedPixels = pixels;
            pending = {};
            pending.zoom = previous->zoom;
            pending.effectiveZoom = effectiveZoom;
            pending.requestedScale = requested;
            pending.canonicalScale = urpdf::RenderScaleForBucket(target);
            pending.dpi = previousDpi * 96;
            pending.viewportWidth = previous->width;
            pending.viewportHeight = previous->height;
            pending.prefetch = margin;
            pending.overlap = overlap;
            pending.kind = request.key.kind;
        }

        void Job(DocumentRenderMetrics& doc, urpdf::PageBitmapCacheKey const& key, PageRenderMetrics& m)
        {
            m.kind = key.kind;
            m.documentId = key.documentId;
            m.pageNumber = key.pageIndex + 1;
            m.rotation = key.rotation;
            m.zoom = pending.zoom;
            m.effectiveZoom = pending.effectiveZoom;
            m.dpi = pending.dpi;
            m.viewportWidth = pending.viewportWidth;
            m.viewportHeight = pending.viewportHeight;
            m.prefetch = pending.prefetch;
            m.overlap = pending.overlap;
            m.requestedScale = pending.requestedScale;
            m.canonicalScale = pending.canonicalScale;
            m.renderScaleBucket = key.renderScaleBucket;
            m.renderScale = urpdf::RenderScaleForBucket(key.renderScaleBucket);
            if (key.kind == urpdf::PageBitmapKind::tile)
            {
                m.outsidePixels = (std::max)(0.0, static_cast<double>(m.pixelCount) - submittedPixels);
                doc.tilesRendered += m.pixelCount > 0;
                doc.listsRecorded += m.recordedList;
                doc.outsideTilePixels += m.outsidePixels;
            }
            jobs << Time() << ',' << submittedView << ',' << key.documentId << ',' << m.pageNumber << ',' << int(key.kind)
                << ',' << key.rotation << ',' << m.effectiveZoom << ',' << m.dpi << ',' << m.requestedScale
                << ',' << m.canonicalScale << ',' << m.renderScale << ',' << key.column << ',' << key.row
                << ',' << m.pixelWidth << ',' << m.pixelHeight << ',' << m.queueMs << ',' << m.elapsedMs
                << ',' << m.copyMs << ',' << m.recordedList << ',' << m.outsidePixels << ',' << int(m.status) << '\n';
        }

        void Attach(double ms) { attachMs += ms; }

        void Sample(DocumentRenderMetrics& doc, urpdf::RenderCoverage coverage, RenderMemoryMetrics const& mem,
            urpdf::TilePresentation swap, bool busy, double base, bool book)
        {
            const auto& v = *previous;
            doc.coverage = coverage;
            doc.viewTiming.Sample(coverage, Clock::now());
            doc.partialSwaps += swap == urpdf::TilePresentation::partial;
            if (swap == urpdf::TilePresentation::waiting && swapStart == Clock::time_point{}) { swapStart = doc.viewTiming.start; }
            double swapMs = -1;
            if (swap == urpdf::TilePresentation::complete || swap == urpdf::TilePresentation::partial)
            {
                swapMs = Millis(Clock::now() - (swapStart == Clock::time_point{} ? doc.viewTiming.start : swapStart)).count();
                swapStart = {};
            }
            const auto& t = doc.viewTiming;
            const auto& c = mem.cache;
            views << Time() << ',' << t.sequence << ',' << document << ',' << rotation << ',' << previousDpi * 96
                << ',' << v.zoom * base << ',' << v.width << ',' << v.height << ',' << v.offsetX << ',' << v.offsetY
                << ',' << size.width << ',' << size.height << ',' << margin << ',' << overlap << ',' << coverage.pages
                << ',' << coverage.missingPages << ',' << coverage.tiles << ',' << coverage.missingTiles << ',' << coverage.missingPixels
                << ',' << doc.firstPageAttachedMs.value_or(-1) << ',' << t.firstTileMs.value_or(-1) << ',' << t.completeMs.value_or(-1)
                << ',' << t.interrupted << ',' << int(swap) << ',' << std::exchange(attachMs, 0.0)
                << ',' << c.bytes << ',' << c.peakBytes << ',' << c.hits << ',' << c.misses << ',' << c.evictions << ',' << c.rejected
                << ',' << mem.pendingPageBytes << ',' << mem.pendingTileBytes << ',' << mem.displayListCount
                << ',' << mem.activeTileImages << ',' << mem.pooledTileImages << ',' << mem.workingSetBytes
                << ',' << mem.privateBytes << ',' << busy << ',' << book << ',' << doc.partialSwaps
                << ',' << base << ',' << v.scrollableWidth << ',' << v.scrollableHeight << ',' << swapMs
                << ',' << mem.uncachedSlotBytes << ',' << mem.uncachedTileBytes << '\n';
            if (!busy || coverage.Complete()) { views.flush(); }
        }
    };
}
