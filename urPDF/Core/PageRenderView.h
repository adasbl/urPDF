#pragma once

#include "BitmapLru.h"
#include "PageTileGeometry.h"

#include <vector>

namespace urpdf
{
    struct PageRenderTarget
    {
        PageBitmapCacheKey base;
        PageRect rect;
        PageRenderPlan plan;
        PageTileOptions options;
        bool visible;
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
