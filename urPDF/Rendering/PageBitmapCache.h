#pragma once

// Project
#include "Core/PageBitmapCacheKey.h"
#include "Rendering/PageRenderTypes.h"

// Standard C++
#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <unordered_map>
#include <vector>

namespace winrt::urPDF::implementation
{
    struct PageBitmapCacheViewContext
    {
        std::uint64_t documentId{ 0 };
        int32_t firstPage{ 0 };
        int32_t lastPage{ -1 };
        int rotation{ 0 };
        std::vector<int> renderScaleBuckets;
    };

    using urpdf::PageBitmapCacheKey;
    using urpdf::PageBitmapCacheKeyHash;

    struct PageBitmapCacheMetrics
    {
        std::uint64_t hits{ 0 };
        std::uint64_t misses{ 0 };

        std::optional<double> HitRate() const noexcept
        {
            if (hits == 0 && misses == 0)
            {
                return std::nullopt;
            }

            return static_cast<double>(hits) / (static_cast<double>(hits) + static_cast<double>(misses));
        }
    };

    class PageBitmapCache
    {
        struct CacheEntry
        {
            PageBitmap bitmap;
            std::size_t memoryBytes{ 0 };
            std::list<PageBitmapCacheKey>::iterator lruPosition;
        };

        void MarkAsRecentlyUsed(std::unordered_map<PageBitmapCacheKey, CacheEntry, PageBitmapCacheKeyHash>::iterator cacheEntry);
        bool TryEvictOneEntry();
        void EvictEntry(PageBitmapCacheKey const& key);

        std::size_t m_budgetBytes{ 0 };
        std::size_t m_usedBytes{ 0 };
        PageBitmapCacheMetrics m_metrics;
        bool m_hasViewContext{ false };
        PageBitmapCacheViewContext m_viewContext;
        std::list<PageBitmapCacheKey> m_lru;
        std::unordered_map<PageBitmapCacheKey, CacheEntry, PageBitmapCacheKeyHash> m_entries;

    public:
        explicit PageBitmapCache(std::size_t budgetBytes);

        std::optional<PageBitmap> TryGetBitmap(PageBitmapCacheKey const& key);
        void StoreBitmap(PageBitmapCacheKey const& key, PageBitmap const& bitmap);
        void ClearDocumentEntries(std::uint64_t documentId);

        PageBitmapCacheMetrics GetMetrics() const noexcept { return m_metrics; }

        void SetViewContext(PageBitmapCacheViewContext const& context);
        void TrimToBudget();
    };
}
