#pragma once

#include "PageTileGeometry.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>

namespace urpdf
{
    // One observation per UI pass. A missing preview has no grid yet and
    // must not turn an empty tile range into a completed measurement.
    struct RenderCoverage
    {
        unsigned pages{}, missingPages{}, tiles{}, missingTiles{};
        double missingPixels{};

        bool Complete() const noexcept { return pages && !missingPages && !missingTiles; }

        void Observe(bool attached, double pixels) noexcept
        {
            ++tiles;
            if (!attached)
            {
                ++missingTiles;
                missingPixels += pixels;
            }
        }
    };

    inline double VisibleTilePixels(PageTileGeometry const& tile, LayoutViewport const& view) noexcept
    {
        const auto axis = [](double a, double b, double origin, double extent, double pixels)
        {
            if (!(pixels > 0 && extent > 0 && b > a) || !std::isfinite(b - a)
                || !std::isfinite(extent) || !std::isfinite(origin + extent)) { return 0.0; }
            const auto length = (std::min)(b, origin + extent) - (std::max)(a, origin);
            return length > 0 ? pixels * (length / (b - a)) : 0.0;
        };
        const auto& bounds = tile.contentBounds;
        return axis(tile.topLeft.x, tile.bottomRight.x, view.left, view.width, double(bounds.x1) - bounds.x0)
            * axis(tile.topLeft.y, tile.bottomRight.y, view.top, view.height, double(bounds.y1) - bounds.y0);
    }

    struct ViewTiming
    {
        using Clock = std::chrono::steady_clock;
        Clock::time_point start{};
        std::optional<double> firstTileMs, completeMs;
        unsigned sequence{}, interrupted{};

        void Begin(Clock::time_point now) noexcept
        {
            if (sequence && !completeMs) { ++interrupted; }
            ++sequence;
            start = now;
            firstTileMs.reset();
            completeMs.reset();
        }

        void Sample(RenderCoverage const& coverage, Clock::time_point now) noexcept
        {
            if (!sequence) { return; }
            const double ms = std::chrono::duration<double, std::milli>(now - start).count();
            if (!firstTileMs && coverage.tiles > coverage.missingTiles) { firstTileMs = ms; }
            if (!completeMs && coverage.Complete()) { completeMs = ms; }
        }
    };

    // Experimental grid for the benchmark. Use the entire viewport, including
    // the part outside this page, so scrolling never invalidates the grid.
    inline TileSize CompareTileSizes(double width, double height, TileSize previous) noexcept
    {
        if (!(width > 0 && height > 0) || !std::isfinite(width) || !std::isfinite(height)) { return previous; }
        const auto error = [&](TileSize size)
        {
            const auto x = 4.0 * size.width / width - 1;
            const auto y = 4.0 * size.height / height - 1;
            return x * x + y * y;
        };
        if (!std::isfinite(error(previous))) { return previous; }
        for (auto size : { TileSize{ 256, 256 }, { 512, 512 }, { 1024, 1024 }, { 1024, 256 }, { 256, 1024 } })
        {
            if (error(size) + 1e-12 < error(previous)) { previous = size; }
        }
        return previous;
    }
}
