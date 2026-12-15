#include "PageRenderView.h"

#include <algorithm>
#include <cmath>

namespace urpdf
{
    std::optional<ScrollOffsets> RestoreDpiOffsets(ViewportGeometry const& before,
        ViewportGeometry const& after) noexcept
    {
        if (before.zoom != after.zoom || !ToLayoutViewport(before) || !ToLayoutViewport(after)
            || !std::isfinite(after.scrollableWidth) || after.scrollableWidth < 0
            || !std::isfinite(after.scrollableHeight) || after.scrollableHeight < 0) { return {}; }
        const auto axis = [](double previous, double current, double oldSize, double size, double limit)
        {
            // Allow rounding of the two window edges at different device scales.
            if (std::abs(oldSize - size) > 2 || current >= previous || limit <= current) { return current; }
            return (std::min)(previous, limit);
        };
        const auto x = axis(before.offsetX, after.offsetX, before.width, after.width, after.scrollableWidth);
        const auto y = axis(before.offsetY, after.offsetY, before.height, after.height, after.scrollableHeight);
        if (x == after.offsetX && y == after.offsetY) { return {}; }
        return ScrollOffsets{ x, y };
    }

    bool DpiRefresh::Accept(ViewportGeometry const& view) noexcept
    {
        if (m_pending)
        {
            // ScrollViewer can round offsets to a fractional DIP.
            if (!m_target || std::abs(view.offsetX - m_target->x) > 0.5
                || std::abs(view.offsetY - m_target->y) > 0.5) { return false; }
            m_target.reset();
            m_pending = false;
        }
        m_previous = view;
        return true;
    }

    std::optional<ScrollOffsets> DpiRefresh::Settle(ViewportGeometry const& view) noexcept
    {
        // A second timer tick is a fallback if ChangeView produced no matching event.
        if (m_pending && !m_target && m_previous)
        {
            m_target = RestoreDpiOffsets(*m_previous, view);
            if (m_target) { return m_target; }
        }
        ForgetPosition();
        m_pending = false;
        return {};
    }

    void PageRenderView::AddPage(ViewportGeometry const& viewport, PageRenderTarget const& page,
        PageRasterGeometry const* displayed)
    {
        const auto& base = page.base;
        const auto priority = page.visible ? VisibleBitmapPriority(base) : BitmapPriority::prefetch;
        if (!wanted.emplace(base, priority).second) { return; }
        requests.push_back({ base, priority, std::nullopt });
        if (!page.visible || !displayed || page.plan.mode != PageRenderMode::tiled) { return; }

        const auto view = ToLayoutViewport(viewport);
        const auto grid = PageTileGrid::TryCreate(viewport, page.rect, *displayed, page.plan, page.options);
        if (!view || !grid) { return; }
        // Tile edges are local to the inner page, inside the one-DIP border.
        const double cx = view->left - page.rect.x - 1 + view->width / 2;
        const double cy = view->top - page.rect.y - 1 + view->height / 2;
        const auto range = grid->Requested();
        for (auto row = range.firstRow; row < range.endRow; ++row)
        {
            for (auto col = range.firstColumn; col < range.endColumn; ++col)
            {
                const auto tile = grid->Tile(col, row);
                if (!tile) { continue; }
                const auto key = MakeTileCacheKey(base.documentId, base.pageIndex, base.rotation,
                    page.plan.targetBucket, col, row, page.options);
                const auto rank = grid->Visible().Contains(col, row)
                    ? BitmapPriority::visibleTile : BitmapPriority::prefetch;
                const auto distance = std::hypot((tile->topLeft.x + tile->bottomRight.x) / 2 - cx,
                    (tile->topLeft.y + tile->bottomRight.y) / 2 - cy);
                wanted.emplace(key, rank);
                requests.push_back({ key, rank, tile, distance });
            }
        }
    }

    void PageRenderView::Prioritize()
    {
        std::stable_sort(requests.begin(), requests.end(), [](auto const& a, auto const& b)
        {
            if (a.priority != b.priority) { return a.priority > b.priority; }
            // Prefetch the tile ring before neighboring pages, which have no tile distance.
            if (a.priority == BitmapPriority::prefetch && a.tile.has_value() != b.tile.has_value())
            {
                return a.tile.has_value();
            }
            return a.distance < b.distance;
        });
    }
}
