#pragma once

#include "BitmapLru.h"
#include "PageTileGeometry.h"

#include <vector>

namespace urpdf
{
    // A monitor change can temporarily expand the viewport in DIPs and clamp
    // either offset. Restore only axes whose logical size returned to normal.
    std::optional<ScrollOffsets> RestoreDpiOffsets(ViewportGeometry const& before,
        ViewportGeometry const& after) noexcept;

    struct PageRenderTarget
    {
        PageBitmapCacheKey base;
        PageRect rect;
        PageRenderPlan plan;
        PageTileOptions options;
        bool visible;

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
        BitmapPriority priority;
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
}
