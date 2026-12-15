#pragma once

#include "PageTileOptions.h"

// Standard C++
#include <cstddef>
#include <cstdint>
#include <functional>

namespace urpdf
{
    enum class PageBitmapKind { fullPage, preview, tile };

    struct PageBitmapCacheKey
    {
        std::uint64_t documentId{ 0 };
        int pageIndex{ 0 };
        int rotation{ 0 };
        int renderScaleBucket{ 0 };
        PageBitmapKind kind{ PageBitmapKind::fullPage };
        std::int64_t column{};
        std::int64_t row{};
        TileSize size{};
        int overlap{};

        bool operator==(PageBitmapCacheKey const&) const noexcept = default;
    };

    constexpr PageBitmapCacheKey MakeTileCacheKey(std::uint64_t documentId, int pageIndex,
        int rotation, int renderScaleBucket, std::int64_t column, std::int64_t row,
        PageTileOptions const& options) noexcept
    {
        return { documentId, pageIndex, rotation, renderScaleBucket, PageBitmapKind::tile,
            column, row, options.size, options.overlap };
    }

    struct PageBitmapCacheKeyHash
    {
        std::size_t operator()(PageBitmapCacheKey const& key) const noexcept
        {
            std::size_t hash = std::hash<std::uint64_t>{}(key.documentId);
            const auto combine = [&hash](std::size_t value)
            {
                constexpr auto goldenRatio = sizeof(std::size_t) == 8 ? 0x9e3779b97f4a7c15ull : 0x9e3779b9u;
                hash ^= value + static_cast<std::size_t>(goldenRatio) + (hash << 6) + (hash >> 2);
            };
            combine(std::hash<int>{}(key.pageIndex));
            combine(std::hash<int>{}(key.rotation));
            combine(std::hash<int>{}(key.renderScaleBucket));
            combine(std::hash<PageBitmapKind>{}(key.kind));
            combine(std::hash<std::int64_t>{}(key.column));
            combine(std::hash<std::int64_t>{}(key.row));
            combine(std::hash<int>{}(key.size.width));
            combine(std::hash<int>{}(key.size.height));
            combine(std::hash<int>{}(key.overlap));
            return hash;
        }
    };
}
