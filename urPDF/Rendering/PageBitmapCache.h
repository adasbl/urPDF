#pragma once

#include "Core/BitmapLru.h"
#include "Core/TileBufferSlot.h"
#include "Rendering/PageRenderTypes.h"

#include <variant>

namespace winrt::urPDF::implementation
{
    using urpdf::PageBitmapCacheKey;

    // UI thread only. Page geometry must never be replaced by a tile's bounds.
    class PageBitmapCache
    {
    public:
        explicit PageBitmapCache(std::size_t budget = urpdf::BitmapCacheBudget) : m_cache(budget) {}

        std::optional<PageBitmap> TryGetBitmap(PageBitmapCacheKey const& key);
        std::optional<TileBitmap> TryGetTile(PageBitmapCacheKey const& key);
        bool StoreBitmap(PageBitmapCacheKey const& key, PageBitmap const& bitmap);
        bool StoreTile(PageBitmapCacheKey const& key, TileBitmap const& bitmap);
        urpdf::TileBufferSlot::Ticket TryReserveTile(PageBitmapCacheKey const& key, urpdf::PixmapBounds bounds);

        void SetView(urpdf::BitmapView view) { m_cache.SetView(std::move(view)); }
        std::size_t Budget() const noexcept { return m_cache.Budget(); }
        bool CanStore(PageBitmapCacheKey const& key, std::size_t bytes) const { return m_cache.CanStore(key, bytes); }
        bool Contains(PageBitmapCacheKey const& key) const { return m_cache.Contains(key); }
        void ClearDocumentEntries(std::uint64_t id) { m_cache.ClearDocument(id); }
        void Clear() noexcept { m_cache.Clear(); }
        urpdf::BitmapCacheMetrics GetMetrics() const noexcept { return m_cache.GetMetrics(); }
        std::size_t PendingTileBytes() const noexcept;

    private:
        urpdf::BitmapLru<std::variant<PageBitmap, TileBitmap>> m_cache;
        urpdf::TileBufferSlot m_tileBuffer;
    };
}
