#pragma once

#include "PageBitmapCacheKey.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <list>
#include <optional>
#include <unordered_map>
#include <utility>

namespace urpdf
{
    inline constexpr std::size_t BitmapCacheBudget = 256ull * 1024 * 1024;

    struct BitmapCacheMetrics
    {
        std::uint64_t hits{}, misses{}, evictions{}, rejected{};
        std::size_t bytes{}, peakBytes{};

        std::optional<double> HitRate() const noexcept
        {
            if (!hits && !misses) { return std::nullopt; }
            return static_cast<double>(hits) / (static_cast<double>(hits) + static_cast<double>(misses));
        }
    };

    // Only exact keys in the current view receive protection. A tile on a
    // visible page may itself be offscreen or belong to an old scale.
    enum class BitmapPriority { stale, prefetch, visibleTile, visiblePage, preview, displayedBase, retainedBitmap };
    using BitmapView = std::unordered_map<PageBitmapCacheKey, BitmapPriority, PageBitmapCacheKeyHash>;

    inline BitmapPriority VisibleBitmapPriority(PageBitmapCacheKey const& key) noexcept
    {
        if (key.kind == PageBitmapKind::preview) { return BitmapPriority::preview; }
        if (key.kind == PageBitmapKind::tile) { return BitmapPriority::visibleTile; }
        return BitmapPriority::visiblePage;
    }

    template<typename Bitmap>
    class BitmapLru
    {
        using Key = PageBitmapCacheKey;
        struct Entry
        {
            Bitmap value;
            std::size_t bytes;
            std::list<Key>::iterator position;
        };
        using Entries = std::unordered_map<Key, Entry, PageBitmapCacheKeyHash>;

    public:
        explicit BitmapLru(std::size_t budget = BitmapCacheBudget) : m_budget(budget) {}
        BitmapLru(BitmapLru const&) = delete;
        BitmapLru& operator=(BitmapLru const&) = delete;

        void SetView(BitmapView view) { m_view = std::move(view); }
        std::size_t Budget() const noexcept { return m_budget; }
        BitmapCacheMetrics GetMetrics() const noexcept { return m_metrics; }
        bool Contains(Key const& key) const { return m_entries.contains(key); }
        bool IsRequested(Key const& key) const { return Priority(key) != BitmapPriority::stale; }

        std::optional<Bitmap> Get(Key const& key)
        {
            const auto found = m_entries.find(key);
            if (found == m_entries.end())
            {
                ++m_metrics.misses;
                return std::nullopt;
            }
            ++m_metrics.hits;
            m_lru.splice(m_lru.begin(), m_lru, found->second.position);
            return found->second.value;
        }

        // Check before allocating work buffers. Equal-priority requests never
        // evict each other while wanted, preventing render/evict loops.
        bool CanStore(Key const& key, std::size_t bytes) const
        {
            if (!bytes || bytes > m_budget) { return false; }
            if (bytes <= m_budget - m_metrics.bytes) { return true; }
            const auto priority = Priority(key);
            auto remaining = m_budget - bytes;
            for (auto const& [other, entry] : m_entries)
            {
                const auto p = EvictionPriority(other, key);
                if (other == key || p == BitmapPriority::stale || p < priority) { continue; }
                if (entry.bytes > remaining) { return false; }
                remaining -= entry.bytes;
            }
            return true;
        }

        bool Store(Key const& key, Bitmap value, std::size_t bytes)
        {
            if (!CanStore(key, bytes))
            {
                ++m_metrics.rejected;
                return false;
            }
            if (const auto old = m_entries.find(key); old != m_entries.end()) { Remove(old); }
            while (bytes > m_budget - m_metrics.bytes)
            {
                auto victim = m_lru.rbegin();
                auto lowest = EvictionPriority(*victim, key);
                for (auto it = std::next(victim); it != m_lru.rend() && lowest != BitmapPriority::stale; ++it)
                {
                    if (const auto p = EvictionPriority(*it, key); p < lowest)
                    {
                        lowest = p;
                        victim = it;
                    }
                }
                Remove(m_entries.find(*victim));
                ++m_metrics.evictions;
            }
            m_lru.push_front(key);
            try { m_entries.emplace(key, Entry{ std::move(value), bytes, m_lru.begin() }); }
            catch (...) { m_lru.pop_front(); throw; }
            m_metrics.bytes += bytes;
            if (m_metrics.bytes > m_metrics.peakBytes) { m_metrics.peakBytes = m_metrics.bytes; }
            return true;
        }

        void ClearDocument(std::uint64_t documentId)
        {
            for (auto it = m_entries.begin(); it != m_entries.end();)
            {
                if (it->first.documentId == documentId) { Remove(it++); }
                else { ++it; }
            }
            std::erase_if(m_view, [=](auto const& item) { return item.first.documentId == documentId; });
        }

        void Clear() noexcept
        {
            m_entries.clear();
            m_lru.clear();
            m_view.clear();
            m_metrics = {};
        }

    private:
        BitmapPriority Priority(Key const& key) const
        {
            const auto found = m_view.find(key);
            return found == m_view.end() ? BitmapPriority::stale : found->second;
        }

        // A displayed base may yield its space only to its own replacement.
        // During a swap retainedBitmap keeps both layers charged until presentation.
        BitmapPriority EvictionPriority(Key const& current, Key const& incoming) const
        {
            const auto priority = Priority(current);
            if (priority == BitmapPriority::displayedBase && incoming.kind != PageBitmapKind::tile
                && current.documentId == incoming.documentId && current.pageIndex == incoming.pageIndex
                && Priority(incoming) >= BitmapPriority::visiblePage)
            {
                return BitmapPriority::stale;
            }
            return priority;
        }

        void Remove(typename Entries::iterator it)
        {
            m_metrics.bytes -= it->second.bytes;
            m_lru.erase(it->second.position);
            m_entries.erase(it);
        }

        std::size_t m_budget;
        BitmapCacheMetrics m_metrics;
        BitmapView m_view;
        std::list<Key> m_lru;
        Entries m_entries;
    };
}
