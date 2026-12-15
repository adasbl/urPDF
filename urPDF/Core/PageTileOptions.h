#pragma once

#include "PdfRenderScale.h"

#include <cstddef>
#include <cstdint>

namespace urpdf
{
    struct TileSize
    {
        int width{}, height{};

        constexpr TileSize() = default;
        constexpr TileSize(int w, int h) noexcept : width(w), height(h) {}
        bool operator==(TileSize const&) const noexcept = default;

        constexpr std::int64_t BufferWidth(int overlap) const noexcept { return width + 2LL * overlap; }
        constexpr std::int64_t BufferHeight(int overlap) const noexcept { return height + 2LL * overlap; }

        bool IsValid(int overlap) const noexcept
        {
            std::size_t bytes{};
            return width > 0 && height > 0 && overlap >= 0
                && TryBitmapBufferSize(BufferWidth(overlap), BufferHeight(overlap), bytes);
        }
    };

    struct PageTileOptions
    {
        TileSize size{ 512, 512 }; // In pixels along the rotated raster axes.
        int prefetch{ 1 }; // Rings of tiles around the visible range.
        int overlap{ 0 }; // Extra raster pixels on each internal edge.
    };
}
