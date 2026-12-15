#pragma once

#include "Core/PageRenderPlan.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

extern "C" {
#include <mupdf/fitz.h>
}

namespace winrt::urPDF::implementation
{
    inline bool ValidPageBounds(fz_rect bounds) noexcept
    {
        return std::isfinite(bounds.x0) && std::isfinite(bounds.y0) && std::isfinite(bounds.x1) && std::isfinite(bounds.y1)
            && bounds.x1 > bounds.x0 && bounds.y1 > bounds.y0 && !fz_is_infinite_rect(bounds);
    }

    // A valid raster may be too large for a single bitmap.
    inline bool MeasurePageRaster(fz_rect pageBounds, int rotation, int bucket, fz_matrix& transform, fz_irect& bbox)
    {
        if (!ValidPageBounds(pageBounds)) { return false; }
        const double scale = urpdf::RenderScaleForBucket(bucket);
        if (scale <= 0.0 || scale > (std::numeric_limits<float>::max)()) { return false; }
        const float rasterScale = static_cast<float>(scale);
        if (rasterScale == 0.0f) { return false; }
        transform = fz_concat(fz_scale(rasterScale, rasterScale), fz_rotate(urpdf::NormalizeRotation(rotation)));
        const fz_rect rect = fz_transform_rect(pageBounds, transform);
        // The display-list scissor must represent every integer tile edge as a float.
        constexpr int exactLimit = 1 << std::numeric_limits<float>::digits;
        for (float coordinate : { rect.x0, rect.y0, rect.x1, rect.y1 })
        {
            if (!std::isfinite(coordinate) || std::abs(coordinate) > exactLimit) { return false; }
        }
        bbox = fz_round_rect(rect);
        if (bbox.x1 == bbox.x0) { ++bbox.x1; }
        if (bbox.y1 == bbox.y0) { ++bbox.y1; }
        return bbox.x1 > bbox.x0 && bbox.y1 > bbox.y0 && bbox.x1 <= exactLimit && bbox.y1 <= exactLimit;
    }

    inline double RequestedPageScale(fz_rect page, int rotation, double layoutWidth, double layoutHeight,
        double zoom, double dpiScale, urpdf::ElementInsets border) noexcept
    {
        const auto size = urpdf::TryPageContentSize({ layoutWidth, layoutHeight }, border);
        if (!size) { return 0; }
        return urpdf::PageRenderScale(double(page.x1) - page.x0, double(page.y1) - page.y0,
            rotation, size->width, size->height, zoom, dpiScale, 0);
    }

    inline std::optional<urpdf::PageRenderPlan> MakePageRenderPlan(fz_rect page, int rotation,
        double layoutWidth, double layoutHeight, double zoom, double dpiScale,
        std::uint64_t threshold = urpdf::MaxBitmapPixels, std::uint64_t previewBudget = urpdf::MaxPreviewPixels,
        urpdf::ElementInsets border = urpdf::DefaultPageBorder)
    {
        const double scale = RequestedPageScale(page, rotation, layoutWidth, layoutHeight, zoom, dpiScale, border);
        return urpdf::PlanPageRender(scale, [&](int bucket) -> std::optional<urpdf::PixmapBounds>
        {
            fz_matrix transform;
            fz_irect box;
            if (!MeasurePageRaster(page, rotation, bucket, transform, box)) { return std::nullopt; }
            return urpdf::PixmapBounds{ box.x0, box.y0, box.x1, box.y1 };
        }, threshold, previewBudget);
    }
}
