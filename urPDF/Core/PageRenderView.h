#pragma once

#include "BitmapLru.h"
#include "PageTileGeometry.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace urpdf
{
    // A monitor change can temporarily expand the viewport in DIPs and clamp
    // either offset. Restore only axes whose logical size returned to normal.
    std::optional<ScrollOffsets> RestoreDpiOffsets(ViewportGeometry const& before,
        ViewportGeometry const& after) noexcept;

    // Keep the last stable viewport through layout changes and asynchronous ChangeView.
    class DpiRefresh
    {
    public:
        void Begin() noexcept { m_pending = true; m_target.reset(); }
        bool Pending() const noexcept { return m_pending; }
        void ForgetPosition() noexcept { m_previous.reset(); m_target.reset(); }
        bool Accept(ViewportGeometry const& view) noexcept;
        std::optional<ScrollOffsets> Settle(ViewportGeometry const& view) noexcept;

    private:
        bool m_pending{};
        std::optional<ViewportGeometry> m_previous;
        std::optional<ScrollOffsets> m_target;
    };

    struct PageRenderTarget
    {
        PageBitmapCacheKey base;
        PageRect rect;
        PageRenderPlan plan;
        PageTileOptions options;
        bool visible{};
        ElementInsets border{ DefaultPageBorder };

        LayoutViewport LocalViewport(LayoutViewport view) const noexcept
        {
            view.left -= rect.x + border.left;
            view.top -= rect.y + border.top;
            return view;
        }

        bool Matches(PageBitmapCacheKey const& key) const noexcept
        {
            if (key.kind != PageBitmapKind::tile) { return key == base; }
            return plan.mode == PageRenderMode::tiled && key == MakeTileCacheKey(base.documentId,
                base.pageIndex, base.rotation, plan.targetBucket, key.column, key.row, options);
        }
    };

    struct BitmapRequest
    {
        PageBitmapCacheKey key;
        BitmapPriority priority{};
        std::optional<PageTileGeometry> tile;
        double distance{};
    };

    // Built on the UI thread after restoring all available base images.
    struct PageRenderView
    {
        BitmapView wanted;
        std::vector<BitmapRequest> requests;

        void AddPage(ViewportGeometry const& viewport, PageRenderTarget const& page,
            PageRasterGeometry const* displayed);
        void Prioritize();
    };

    struct TileViewScale
    {
        std::uint64_t documentId{}, generation{};
        int rotation{};
        double zoom{}, dpi{};
        bool operator==(TileViewScale const&) const noexcept = default;
    };

    enum class TilePresentation { progressive, waiting, complete, partial };

    // The queue and LRU own the bitmaps. Keep just the scale and deadline here
    // so the visible set can change on every scroll without restarting the wait.
    class TileSwap
    {
    public:
        using Clock = std::chrono::steady_clock;
        explicit TileSwap(std::chrono::milliseconds limit = std::chrono::milliseconds(250)) : m_limit(limit) {}

        void Reset() noexcept { m_scale.reset(); m_started.reset(); }
        bool Waiting() const noexcept { return m_started.has_value(); }
        Clock::time_point Deadline() const { return m_started.value() + m_limit; }

        template<typename Ready, typename Blocked>
        TilePresentation Evaluate(TileViewScale scale, BitmapView const& view, Clock::time_point now,
            Ready ready, Blocked blocked)
        {
            if (!std::isfinite(scale.zoom) || !std::isfinite(scale.dpi) || scale.zoom <= 0 || scale.dpi <= 0)
            {
                Reset();
                return TilePresentation::progressive;
            }
            if (m_scale != scale)
            {
                const bool sameDocument = m_scale && m_scale->documentId == scale.documentId
                    && m_scale->generation == scale.generation && m_scale->rotation == scale.rotation;
                m_scale = scale;
                m_started.reset();
                if (sameDocument) { m_started = now; }
            }
            if (!Waiting()) { return TilePresentation::progressive; }

            bool missing = false;
            for (auto const& [key, priority] : view)
            {
                if (priority != BitmapPriority::visibleTile && priority != BitmapPriority::preview) { continue; }
                if (ready(key)) { continue; }
                if (blocked(key) || now >= Deadline())
                {
                    m_started.reset();
                    return TilePresentation::partial;
                }
                missing = true;
            }
            if (missing) { return TilePresentation::waiting; }
            m_started.reset();
            return TilePresentation::complete;
        }

    private:
        std::chrono::milliseconds m_limit;
        std::optional<TileViewScale> m_scale;
        std::optional<Clock::time_point> m_started;
    };
}
