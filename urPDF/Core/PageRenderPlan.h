#pragma once

#include "Core/PageCoordinateGeometry.h"
#include "Core/PdfRenderScale.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace urpdf
{
    // Fallback for pages not yet realized by the repeater.
    inline constexpr ElementInsets DefaultPageBorder{ 1, 1, 1, 1 };

    enum class PageRenderMode { fullPage, tiled };

    struct PageRenderPlan
    {
        PageRenderMode mode{};
        int targetBucket{};
        PixmapBounds targetBounds;
        std::optional<int> previewBucket;
    };

    constexpr std::uint64_t MaxPreviewPixels = 4ull * 1024 * 1024;
    // The smallest positive float is an exact power of two, at level zero.
    constexpr int MinRasterBucket = (std::numeric_limits<float>::min_exponent
        - std::numeric_limits<float>::digits + 1 - MinRenderScaleExponent) * RenderScaleLevels + 1;

    inline bool FitsPageBitmap(PixmapBounds bounds, std::uint64_t pixelBudget) noexcept
    {
        const auto width = static_cast<std::int64_t>(bounds.x1) - bounds.x0;
        const auto height = static_cast<std::int64_t>(bounds.y1) - bounds.y0;
        std::size_t bytes = 0;
        return TryBitmapBufferSize(width, height, bytes) && bytes / BitmapBytesPerPixel <= pixelBudget;
    }

    struct PagePixelLimits
    {
        std::uint64_t threshold{ MaxBitmapPixels };
        std::uint64_t preview{ MaxPreviewPixels };
    };

    // Each visible page must be able to keep its base. If even the normal preview
    // exceeds its share, reserve half of that share for detail tiles.
    inline PagePixelLimits VisiblePageLimits(std::size_t budget, std::size_t visiblePages,
        PagePixelLimits limits = {}) noexcept
    {
        const auto share = budget / BitmapBytesPerPixel / (std::max)(std::size_t{ 1 }, visiblePages);
        limits.threshold = (std::min)(limits.threshold, share);
        if (limits.preview > limits.threshold) { limits.preview = limits.threshold / 2; }
        return limits;
    }

    // Measure using the rasterizer's rounding rules, without allocating a bitmap.
    template<typename Measure>
    std::optional<PageRenderPlan> PlanPageRender(double requestedScale, Measure measure,
        std::uint64_t threshold = MaxBitmapPixels, std::uint64_t previewBudget = MaxPreviewPixels)
    {
        const int target = RenderScaleBucket(requestedScale);
        if (target < MinRasterBucket) { return std::nullopt; }
        const auto bounds = measure(target);
        if (!bounds || bounds->x1 <= bounds->x0 || bounds->y1 <= bounds->y0) { return std::nullopt; }
        if (FitsPageBitmap(*bounds, threshold))
        {
            return PageRenderPlan{ PageRenderMode::fullPage, target, *bounds, std::nullopt };
        }

        previewBudget = (std::min)(previewBudget, threshold);
        const int preview = SelectLimitedRenderScaleBucket(target - 1, [&](int bucket)
        {
            const auto candidate = measure(bucket);
            return candidate && FitsPageBitmap(*candidate, previewBudget);
        }, MinRasterBucket);
        if (preview <= 0) { return std::nullopt; }
        return PageRenderPlan{ PageRenderMode::tiled, target, *bounds, preview };
    }
}
