#pragma once

// Standard C++
#include <cstddef>
#include <cstdint>
#include <functional>

namespace urpdf
{
    struct PageBitmapCacheKey
    {
        std::uint64_t documentId{ 0 };
        int pageIndex{ 0 };
        int rotation{ 0 };
        int renderScaleBucket{ 0 };

        bool operator==(PageBitmapCacheKey const& other) const noexcept
        {
            return documentId == other.documentId && pageIndex == other.pageIndex
                && rotation == other.rotation && renderScaleBucket == other.renderScaleBucket;
        }
    };

    struct PageBitmapCacheKeyHash
    {
        std::size_t operator()(PageBitmapCacheKey const& key) const noexcept
        {
            std::size_t hash = std::hash<std::uint64_t>{}(key.documentId);
            const auto combine = [&hash](std::size_t value)
            {
                hash ^= value + static_cast<std::size_t>(0x9e3779b9) + (hash << 6) + (hash >> 2);
            };
            combine(std::hash<int>{}(key.pageIndex));
            combine(std::hash<int>{}(key.rotation));
            combine(std::hash<int>{}(key.renderScaleBucket));
            return hash;
        }
    };
}
