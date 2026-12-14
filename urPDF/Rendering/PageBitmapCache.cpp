#include "pch.h"
#include "Rendering/PageBitmapCache.h"
#include <winrt/Windows.Storage.Streams.h>

namespace winrt::urPDF::implementation
{
    std::optional<PageBitmap> PageBitmapCache::TryGetBitmap(PageBitmapCacheKey const& key)
    {
        if (key.kind == urpdf::PageBitmapKind::tile) { return std::nullopt; }
        if (auto value = m_cache.Get(key)) { return std::get<PageBitmap>(*value); }
        return std::nullopt;
    }

    std::optional<TileBitmap> PageBitmapCache::TryGetTile(PageBitmapCacheKey const& key)
    {
        if (key.kind != urpdf::PageBitmapKind::tile) { return std::nullopt; }
        if (auto value = m_cache.Get(key)) { return std::get<TileBitmap>(*value); }
        return std::nullopt;
    }

    bool PageBitmapCache::StoreBitmap(PageBitmapCacheKey const& key, PageBitmap const& bitmap)
    {
        return key.kind != urpdf::PageBitmapKind::tile && bitmap.source
            && m_cache.Store(key, bitmap, bitmap.source.PixelBuffer().Capacity());
    }

    bool PageBitmapCache::StoreTile(PageBitmapCacheKey const& key, TileBitmap const& bitmap)
    {
        const auto& b = bitmap.bounds;
        if (key.kind != urpdf::PageBitmapKind::tile || !bitmap.source
            || static_cast<std::int64_t>(b.x1) - b.x0 != bitmap.source.PixelWidth()
            || static_cast<std::int64_t>(b.y1) - b.y0 != bitmap.source.PixelHeight()) { return false; }
        return m_cache.Store(key, bitmap, bitmap.source.PixelBuffer().Capacity());
    }

    urpdf::TileBufferSlot::Ticket PageBitmapCache::TryReserveTile(
        PageBitmapCacheKey const& key, urpdf::PixmapBounds bounds)
    {
        if (!m_cache.IsRequested(key) || Contains(key) || !CanStore(key, urpdf::RasterBufferBytes(bounds))) { return {}; }
        return m_tileBuffer.TryReserve(key, bounds);
    }

    std::size_t PageBitmapCache::PendingTileBytes() const noexcept
    {
        const auto pending = m_tileBuffer.Pending();
        return pending ? pending->bufferBytes : 0;
    }
}
