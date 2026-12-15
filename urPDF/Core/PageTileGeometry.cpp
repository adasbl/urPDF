#include "PageTileGeometry.h"
#include "PageCoordinateMapping.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace urpdf
{
    namespace
    {
        struct AxisRange
        {
            std::int64_t first, end, count;
        };

        AxisRange IntersectAxis(double viewStart, double viewLength, double pageStart,
            double imageStart, double imageLength, double origin, double step, std::int64_t pixels, int side) noexcept
        {
            const double local = viewStart - pageStart;
            const double start = (std::max)({ local, imageStart, origin });
            const double end = (std::min)({ local + viewLength, imageStart + imageLength,
                origin + static_cast<double>(pixels) * step });
            if (start >= end) { return {}; }

            const auto count = (pixels + side - 1) / side;
            // Subtracting a large page offset after undoing zoom loses precision.
            // Estimate that error in layout DIPs, capped at 0.001 raster pixels.
            const double magnitude = (std::max)({ std::abs(viewStart), std::abs(pageStart), viewLength, imageLength });
            const double tolerance = (std::min)(0.001, 16 * std::numeric_limits<double>::epsilon() * magnitude / step) / side;
            const auto index = [&](double edge)
            {
                const double position = std::clamp((edge - origin) / step / side, 0.0, static_cast<double>(count));
                const double nearest = std::round(position);
                return std::abs(position - nearest) <= tolerance ? nearest : position;
            };
            return { static_cast<std::int64_t>(std::floor(index(start))),
                static_cast<std::int64_t>(std::ceil(index(end))), count };
        }
    }

    std::optional<TilePlacement> PlaceTile(PageTileGeometry const& tile, PixmapBounds buffer) noexcept
    {
        const auto& r = tile.renderBounds;
        const auto& c = tile.contentBounds;
        if (buffer.x0 != r.x0 || buffer.y0 != r.y0 || buffer.x1 != r.x1 || buffer.y1 != r.y1
            || c.x0 < r.x0 || c.y0 < r.y0 || c.x1 > r.x1 || c.y1 > r.y1
            || c.x1 <= c.x0 || c.y1 <= c.y0) { return {}; }

        const double width = tile.bottomRight.x - tile.topLeft.x;
        const double height = tile.bottomRight.y - tile.topLeft.y;
        if (!(width > 0 && height > 0) || !std::isfinite(width) || !std::isfinite(height)) { return {}; }
        // Reuse the exact edges for unpadded tiles, including partial last rows and columns.
        if (c.x0 == r.x0 && c.y0 == r.y0 && c.x1 == r.x1 && c.y1 == r.y1)
        {
            return TilePlacement{ { tile.topLeft.x, tile.topLeft.y, width, height }, { 0, 0, width, height } };
        }
        const double dx = width / (double(c.x1) - c.x0);
        const double dy = height / (double(c.y1) - c.y0);
        const double left = (double(c.x0) - r.x0) * dx;
        const double top = (double(c.y0) - r.y0) * dy;
        const TilePlacement placement{ { tile.topLeft.x - left, tile.topLeft.y - top,
            (double(r.x1) - r.x0) * dx, (double(r.y1) - r.y0) * dy }, { left, top, width, height } };
        const auto& image = placement.image;
        if (!(dx > 0 && dy > 0) || !std::isfinite(image.width) || !std::isfinite(image.height)
            || !std::isfinite(image.x + image.width) || !std::isfinite(image.y + image.height)) { return {}; }
        return placement;
    }

    bool PageTileRange::Contains(std::int64_t column, std::int64_t row) const noexcept
    {
        return column >= firstColumn && column < endColumn && row >= firstRow && row < endRow;
    }

    std::optional<PageTileGrid> PageTileGrid::TryCreate(ViewportGeometry const& viewport,
        PageRect page, PageRasterGeometry const& displayed, PageRenderPlan const& target,
        PageTileOptions options, ElementInsets border) noexcept
    {
        const auto view = ToLayoutViewport(viewport);
        const auto size = TryPageContentSize({ page.width, page.height }, border);
        const auto bounds = target.targetBounds;
        const double scale = RenderScaleForBucket(target.targetBucket);
        if (!view || !size || !std::isfinite(page.x) || !std::isfinite(page.y) || scale <= 0
            || bounds.x1 <= bounds.x0 || bounds.y1 <= bounds.y0
            || options.prefetch < 0 || !options.size.IsValid(options.overlap))
        {
            return std::nullopt;
        }

        const auto mapping = PageCoordinateMapping::TryCreate(displayed, *size);
        if (!mapping) { return std::nullopt; }
        const auto image = mapping->BitmapRect();
        const auto zero = mapping->PdfToElementPoint({ 0, 0 });
        const auto& m = displayed.transform;
        // MuPDF applies the same quarter turn at both scales, with no translation
        // in the target matrix. Map the PDF origin once, preserving the preview's
        // rounded fringe instead of stretching the target to the preview dimensions.
        if (!zero || m.e != 0 || m.f != 0 || m.a != m.d || m.b != -m.c || (m.a != 0 && m.b != 0)) { return std::nullopt; }
        const double step = image.width / displayed.bitmapSize.width * std::hypot(m.a, m.b) / scale;
        const ElementPoint origin{ zero->x + bounds.x0 * step, zero->y + bounds.y0 * step };
        const auto width = static_cast<std::int64_t>(bounds.x1) - bounds.x0;
        const auto height = static_cast<std::int64_t>(bounds.y1) - bounds.y0;
        const double left = page.x + border.left;
        const double top = page.y + border.top;
        if (!std::isfinite(step) || step <= 0 || !std::isfinite(origin.x) || !std::isfinite(origin.y)
            || !std::isfinite(origin.x + static_cast<double>(width) * step) || !std::isfinite(origin.y + static_cast<double>(height) * step)
            || !std::isfinite(view->left - left + view->width) || !std::isfinite(view->top - top + view->height))
        {
            return std::nullopt;
        }

        PageTileGrid grid;
        const auto x = IntersectAxis(view->left, view->width, left, image.x, image.width, origin.x, step, width, options.size.width);
        const auto y = IntersectAxis(view->top, view->height, top, image.y, image.height, origin.y, step, height, options.size.height);
        if (x.first >= x.end || y.first >= y.end) { return grid; }

        grid.m_bounds = bounds;
        grid.m_options = options;
        grid.m_origin = origin;
        grid.m_dipPerPixel = step;
        grid.m_visible = { x.first, x.end, y.first, y.end };
        const std::int64_t margin = options.prefetch;
        grid.m_requested = {
            (std::max)(x.first - margin, std::int64_t{ 0 }), (std::min)(x.end + margin, x.count),
            (std::max)(y.first - margin, std::int64_t{ 0 }), (std::min)(y.end + margin, y.count) };
        return grid;
    }

    std::optional<PageTileGeometry> PageTileGrid::Tile(std::int64_t column, std::int64_t row) const noexcept
    {
        if (!m_requested.Contains(column, row)) { return std::nullopt; }
        const std::int64_t x = column * m_options.size.width;
        const std::int64_t y = row * m_options.size.height;
        const auto clip = [&](int extra) -> PixmapBounds
        {
            return {
                static_cast<int>(m_bounds.x0 + (std::max)(std::int64_t{ 0 }, x - extra)),
                static_cast<int>(m_bounds.y0 + (std::max)(std::int64_t{ 0 }, y - extra)),
                static_cast<int>((std::min<std::int64_t>)(m_bounds.x1, m_bounds.x0 + x + m_options.size.width + extra)),
                static_cast<int>((std::min<std::int64_t>)(m_bounds.y1, m_bounds.y0 + y + m_options.size.height + extra)) };
        };
        const auto point = [&](std::int64_t px, std::int64_t py) -> ElementPoint
        {
            return { m_origin.x + static_cast<double>(px - m_bounds.x0) * m_dipPerPixel,
                m_origin.y + static_cast<double>(py - m_bounds.y0) * m_dipPerPixel };
        };
        const auto content = clip(0);
        return PageTileGeometry{ content, clip(m_options.overlap),
            point(content.x0, content.y0), point(content.x1, content.y1) };
    }
}
