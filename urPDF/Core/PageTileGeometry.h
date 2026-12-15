#pragma once

#include "DocumentViewState.h"
#include "PageRenderPlan.h"
#include "PageTileOptions.h"

#include <cstdint>
#include <optional>

namespace urpdf
{
    // Half-open ranges, indexed from the top left of the rotated target raster.
    struct PageTileRange
    {
        std::int64_t firstColumn{}, endColumn{}, firstRow{}, endRow{};
        bool Contains(std::int64_t column, std::int64_t row) const noexcept;
    };

    struct PageTileGeometry
    {
        // Absolute MuPDF coordinates. Only renderBounds includes overlap.
        PixmapBounds contentBounds;
        PixmapBounds renderBounds;
        // Edges in unzoomed DIPs relative to the inner page container.
        ElementPoint topLeft;
        ElementPoint bottomRight;
    };

    struct TilePlacement
    {
        ElementRect image; // Entire render buffer, in page-local DIPs.
        ElementRect clip;  // Content only, relative to the image.
    };

    std::optional<TilePlacement> PlaceTile(PageTileGeometry const& tile, PixmapBounds buffer) noexcept;

    class PageTileGrid
    {
    public:
        // The displayed bitmap and target must describe the same page and rotation.
        // Invalid input returns nullopt. An offscreen page has two empty ranges.
        static std::optional<PageTileGrid> TryCreate(ViewportGeometry const& viewport,
            PageRect page, PageRasterGeometry const& displayed, PageRenderPlan const& target,
            PageTileOptions options = {}, ElementInsets border = DefaultPageBorder) noexcept;

        PageTileRange Visible() const noexcept { return m_visible; }
        PageTileRange Requested() const noexcept { return m_requested; }
        std::optional<PageTileGeometry> Tile(std::int64_t column, std::int64_t row) const noexcept;

    private:
        PageTileGrid() = default;
        PageTileRange m_visible{}, m_requested{};
        PageTileOptions m_options{};
        PixmapBounds m_bounds{};
        ElementPoint m_origin{};
        double m_dipPerPixel{};
    };
}
