#pragma once

// Project
#include "Core/PageCoordinateGeometry.h"
#include "Core/BitmapLru.h"
#include "Core/RenderCoverage.h"

// External libraries
extern "C" {
#include <mupdf/fitz.h>
}

// Standard C++
#include <chrono>
#include <cstdint>
#include <optional>

// Windows SDK / WinRT
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>

namespace winrt::urPDF::implementation
{
    enum class PageRenderState
    {
        ready,
        unloaded,
        loading,
        error
    };

    enum class PageRenderOutcome
    {
        applied,
        discarded,
        error
    };

    struct PageRenderMetrics
    {
        urpdf::PageBitmapKind kind{};
        double queueMs{}, copyMs{}, requestedScale{}, canonicalScale{}, dpi{}, effectiveZoom{};
        double viewportWidth{}, viewportHeight{}, outsidePixels{};
        int prefetch{}, overlap{};
        bool recordedList{};
        double elapsedMs{ 0.0 };
        std::uint64_t generation{ 0 };
        double zoom{ 1.0 };
        double renderScale{ 0.0 };
        int renderScaleBucket{ 0 };
        int rotation{ 0 };
        bool bitmapCreated{ false };
        int32_t pixelWidth{ 0 };
        int32_t pixelHeight{ 0 };
        std::uint64_t pixelCount{ 0 };
        std::uint64_t estimatedBufferBytes{ 0 };
        std::uint64_t documentId{ 0 };
        int32_t pageNumber{ 0 };
        PageRenderOutcome status{ PageRenderOutcome::discarded };
    };

    struct RenderMemoryMetrics
    {
        urpdf::BitmapCacheMetrics cache;
        // Estimated BGRA bytes for one buffer per pending request. MuPDF and
        // the UI may temporarily own two copies during conversion.
        std::size_t pendingPageBytes{};
        std::size_t pendingTileBytes{};
        std::size_t uncachedSlotBytes{}, uncachedTileBytes{};
        std::size_t displayListCount{};
        std::size_t activeTileImages{}, pooledTileImages{};
        std::uint64_t workingSetBytes{};
        std::uint64_t privateBytes{};
    };

    struct DocumentRenderMetrics
    {
        urpdf::ViewTiming viewTiming;
        urpdf::RenderCoverage coverage;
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

    // A bitmap and the exact raster geometry that produced it travel together.
    struct PageBitmap
    {
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap source{ nullptr };
        urpdf::PageRasterGeometry geometry;
    };

    struct TileBitmap
    {
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap source{ nullptr };
        urpdf::PixmapBounds bounds;
    };

    struct SoftwarePageBitmap
    {
        winrt::Windows::Graphics::Imaging::SoftwareBitmap source{ nullptr };
        urpdf::PageRasterGeometry geometry;
    };

    struct PageSlot
    {
        fz_rect pdfBounds{};
        PageRenderState state{ PageRenderState::unloaded };
        std::optional<PageBitmap> bitmap;
        std::uint64_t generation{ 0 };
        urpdf::PageBitmapCacheKey bitmapKey{};
        std::optional<PageRenderMetrics> lastRenderMetrics;

        bool Ready(urpdf::PageBitmapCacheKey const& key, std::uint64_t current) const noexcept
        {
            return bitmap && state == PageRenderState::ready && generation == current && bitmapKey == key;
        }
    };

    enum class PageRenderPriority
    {
        visible = 0,
        prefetch = 1
    };

    struct PageRenderRequest
    {
        int32_t pageIndex{ 0 };
        PageRenderPriority priority{ PageRenderPriority::visible };
        int32_t distance{ 0 };
    };

    struct PageViewRange
    {
        int32_t firstVisible{ 0 };
        int32_t lastVisible{ -1 };
        int32_t keepFirst{ 0 };
        int32_t keepLast{ -1 };
    };
}
