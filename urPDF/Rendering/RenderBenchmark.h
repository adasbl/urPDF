#pragma once

// Compiled only in the opt-in, unpackaged measurement build. No path, text
// or other document content is written to the trace.
#include "Core/PageRenderView.h"
#include "Rendering/PageRenderTypes.h"

#include <Windows.h>
#include <chrono>
#include <filesystem>
#include <memory>
#include <utility>
#include <fstream>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace winrt::urPDF::implementation
{
    class RenderBenchmark
    {
        using Clock = std::chrono::steady_clock;
        using Millis = std::chrono::duration<double, std::milli>;
        using Composition = winrt::Microsoft::UI::Xaml::Media::CompositionTarget;
        std::ofstream views, jobs;
        std::shared_ptr<std::ofstream> frames;
        winrt::event_token token{};
        Clock::time_point origin{ Clock::now() };
        urpdf::TileSize size{ 512, 512 };
        bool adaptive{};
        int margin{ 1 }, overlap{};
    public:
        static int Option(const wchar_t* name, int fallback, int maximum = 1)
        {
            wchar_t value[32]{};
            const auto length = GetEnvironmentVariableW(name, value, 32);
            if (!length || length >= 32) { return fallback; }
            int result = 0;
            for (DWORD i = 0; i < length; ++i)
            {
                if (value[i] < L'0' || value[i] > L'9') { return fallback; }
                const auto next = result * 10LL + (value[i] - L'0');
                if (next > maximum) { return fallback; }
                result = static_cast<int>(next);
            }
            return result;
        }

    private:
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
            frames = std::make_shared<std::ofstream>(dir / L"frames.csv");
            if (!views || !jobs || !*frames) { Shutdown(); return; }
            size = { Option(L"URPDF_BENCH_WIDTH", 512, 8192), Option(L"URPDF_BENCH_HEIGHT", 512, 8192) };
            margin = Option(L"URPDF_BENCH_RING", 1) == 1;
            overlap = Option(L"URPDF_BENCH_OVERLAP", 0) == 1;
            if (!size.IsValid(overlap) || size.width < 256 || size.height < 256) { size = { 512, 512 }; }
            adaptive = Option(L"URPDF_BENCH_ADAPTIVE", 0) == 1;
            if (Option(L"URPDF_BENCH_PREVIEW", 4, 4) == 2) { preview /= 2; }
            if (Option(L"URPDF_BENCH_THRESHOLD", 16, 16) == 8) { threshold /= 2; }
            if (Option(L"URPDF_BENCH_PRESSURE", 0)) { budget = std::size_t{ 20 } << 20; }
            injectFailure = Option(L"URPDF_BENCH_FAIL", 0) == 1;
            views << "ms,view,doc,rotation,dpi,zoom,w,h,x,y,tileW,tileH,ring,overlap,pages,missingPages,tiles,missingTiles,missingPixels,firstPage,firstTile,complete,interrupted,swap,attachMs,cache,peak,hits,misses,evictions,rejected,pendingPage,pendingTile,lists,active,pool,ws,private,busy,book,partialSwaps,baseScale,scrollW,scrollH,swapMs,uncachedSlotBytes,uncachedTileBytes,slotReuses\n";
            jobs << "ms,view,doc,page,kind,rotation,zoom,dpi,request,canonical,actual,col,row,w,h,queueMs,renderMs,copyMs,list,outsidePixels,status\n";
            *frames << "ms\n";
            token = Composition::Rendering([weak = std::weak_ptr(frames), start = origin](auto const&, auto const&)
            {
                if (auto stream = weak.lock()) { *stream << Millis(Clock::now() - start).count() << '\n'; }
            });
        }

        bool Enabled() const noexcept { return frames != nullptr; }
        void Shutdown() noexcept
        {
            frames.reset();
            if (token.value)
            {
                try { Composition::Rendering(std::exchange(token, winrt::event_token{})); } catch (...) {}
            }
            if (views.is_open()) { views.close(); }
            if (jobs.is_open()) { jobs.close(); }
        }
        ~RenderBenchmark() { Shutdown(); }

        urpdf::PageTileOptions Options() const { return { size, margin, overlap }; }
        void Adapt(urpdf::ViewportGeometry const& v, double dpi)
        {
            if (!adaptive) { return; }
            const double factor = dpi * urpdf::RenderSupersampling;
            size = urpdf::CompareTileSizes(v.width * factor, v.height * factor, size);
        }

        void Job(urpdf::PageBitmapCacheKey const& key, PageRenderMetrics const& m)
        {
            if (!Enabled()) { return; }
            jobs << Time() << ',' << m.view << ',' << key.documentId << ',' << m.pageNumber << ',' << int(key.kind)
                << ',' << key.rotation << ',' << m.effectiveZoom << ',' << m.dpi << ',' << m.requestedScale
                << ',' << m.canonicalScale << ',' << m.renderScale << ',' << key.column << ',' << key.row
                << ',' << m.pixelWidth << ',' << m.pixelHeight << ',' << m.queueMs << ',' << m.renderMs
                << ',' << m.copyMs << ',' << m.recordedList << ',' << m.outsidePixels << ',' << int(m.status) << '\n';
        }

        void Sample(DocumentRenderMetrics const& doc, urpdf::RenderDiagnostics const& diagnostics,
            RenderMemoryMetrics const& mem, urpdf::TilePresentation swap, bool busy, double base, bool book)
        {
            if (!Enabled() || !diagnostics.previous) { return; }
            const auto& v = *diagnostics.previous;
            const auto& coverage = doc.coverage;
            const auto& t = doc.viewTiming;
            const auto& c = mem.cache;
            views << Time() << ',' << t.sequence << ',' << diagnostics.document << ',' << diagnostics.rotation << ',' << diagnostics.previousDpi * 96
                << ',' << diagnostics.effectiveZoom << ',' << v.width << ',' << v.height << ',' << v.offsetX << ',' << v.offsetY
                << ',' << size.width << ',' << size.height << ',' << margin << ',' << overlap << ',' << coverage.pages
                << ',' << coverage.missingPages << ',' << coverage.tiles << ',' << coverage.missingTiles << ',' << coverage.missingPixels
                << ',' << doc.firstPageAttachedMs.value_or(-1) << ',' << t.firstTileMs.value_or(-1) << ',' << t.completeMs.value_or(-1)
                << ',' << t.interrupted << ',' << int(swap) << ',' << diagnostics.attachMs
                << ',' << c.bytes << ',' << c.peakBytes << ',' << c.hits << ',' << c.misses << ',' << c.evictions << ',' << c.rejected
                << ',' << mem.pendingPageBytes << ',' << mem.pendingTileBytes << ',' << mem.displayListCount
                << ',' << mem.activeTileImages << ',' << mem.pooledTileImages << ',' << mem.workingSetBytes
                << ',' << mem.privateBytes << ',' << busy << ',' << book << ',' << doc.partialSwaps
                << ',' << base << ',' << v.scrollableWidth << ',' << v.scrollableHeight << ',' << diagnostics.swapMs
                << ',' << mem.uncachedSlotBytes << ',' << mem.uncachedTileBytes << ',' << doc.slotReuses << '\n';
            if (!busy || coverage.Complete()) { jobs.flush(); frames->flush(); views.flush(); }
        }
    };
}
