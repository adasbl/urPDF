#pragma once

#include "Core/PageLayoutGeometry.h"

// Standard C++
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace urpdf
{
    // Effective zoom = base layout scale * ScrollViewer.ZoomFactor. Functions returning
    // double use 0.0 for invalid input, matching PdfRenderScale.h.
    constexpr double MinZoomFactor = 0.1;
    constexpr double MaxEffectiveZoom = 10.0;

    // Unscaled layout DIPs of the longest page edge kept at base scale 1.0. Covers A0
    // (4493 DIP) and architectural E sheets; longer pages shrink so they span at most
    // 600 DIP at MinZoomFactor.
    constexpr double MaxUnscaledPageDip = 6000.0;

    constexpr std::array<double, 15> ZoomPresets{
        0.1, 0.25, 0.33, 0.5, 0.67, 0.75, 1.0, 1.25, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0, 10.0 };

    // Relative tolerance so float ZoomFactor round trips do not stall on the current preset.
    constexpr double ZoomPresetTolerance = 1e-3;

    inline bool IsPositiveZoom(double value) noexcept
    {
        return std::isfinite(value) && value > 0.0;
    }

    inline double EffectiveZoom(double baseLayoutScale, double zoomFactor) noexcept
    {
        if (!IsPositiveZoom(baseLayoutScale) || !IsPositiveZoom(zoomFactor)) { return 0.0; }
        const double zoom = baseLayoutScale * zoomFactor;
        return IsPositiveZoom(zoom) ? zoom : 0.0;
    }

    inline double ZoomFactorForEffectiveZoom(double baseLayoutScale, double effectiveZoom) noexcept
    {
        if (!IsPositiveZoom(baseLayoutScale) || !IsPositiveZoom(effectiveZoom)) { return 0.0; }
        const double zoomFactor = effectiveZoom / baseLayoutScale;
        return IsPositiveZoom(zoomFactor) ? zoomFactor : 0.0;
    }

    inline double MaxZoomFactorForBase(double baseLayoutScale) noexcept
    {
        return ZoomFactorForEffectiveZoom(baseLayoutScale, MaxEffectiveZoom);
    }

    // Uses the longest edge of unrotated layout sizes, so rotation and book view keep the scale.
    // Pages without a valid size are ignored; documents without any use 1.0.
    inline double CalculateBaseLayoutScale(std::vector<PageSize> const& pageSizes) noexcept
    {
        double longestEdge = 0.0;
        for (auto const& size : pageSizes)
        {
            if (!IsPositiveZoom(size.width) || !IsPositiveZoom(size.height)) { continue; }
            longestEdge = (std::max)({ longestEdge, size.width, size.height });
        }
        if (longestEdge <= MaxUnscaledPageDip) { return 1.0; }
        return MaxUnscaledPageDip / longestEdge;
    }

    // Returns nullopt for invalid input or when no preset lies beyond the current zoom.
    inline std::optional<double> NextZoomIn(double effectiveZoom) noexcept
    {
        if (!IsPositiveZoom(effectiveZoom)) { return std::nullopt; }
        const double threshold = effectiveZoom * (1.0 + ZoomPresetTolerance);
        for (double preset : ZoomPresets)
        {
            if (preset > threshold) { return preset; }
        }
        return std::nullopt;
    }

    inline std::optional<double> NextZoomOut(double effectiveZoom) noexcept
    {
        if (!IsPositiveZoom(effectiveZoom)) { return std::nullopt; }
        const double threshold = effectiveZoom * (1.0 - ZoomPresetTolerance);
        for (auto it = ZoomPresets.rbegin(); it != ZoomPresets.rend(); ++it)
        {
            if (*it < threshold) { return *it; }
        }
        return std::nullopt;
    }
}
