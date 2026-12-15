#pragma once

#include "PageBitmapCacheKey.h"
#include "PageCoordinateGeometry.h"
#include "PdfRenderScale.h"

#include <memory>

namespace urpdf
{
    inline std::size_t RasterBufferBytes(PixmapBounds bounds) noexcept
    {
        std::size_t bytes{};
        TryBitmapBufferSize(static_cast<std::int64_t>(bounds.x1) - bounds.x0,
            static_cast<std::int64_t>(bounds.y1) - bounds.y0, bytes);
        return bytes;
    }

    inline bool FitsTileBuffer(PageBitmapCacheKey const& key, PixmapBounds bounds) noexcept
    {
        return key.kind == PageBitmapKind::tile && key.column >= 0 && key.row >= 0
            && key.size.IsValid(key.overlap) && bounds.x1 > bounds.x0 && bounds.y1 > bounds.y0
            && static_cast<std::int64_t>(bounds.x1) - bounds.x0 <= key.size.BufferWidth(key.overlap)
            && static_cast<std::int64_t>(bounds.y1) - bounds.y0 <= key.size.BufferHeight(key.overlap);
    }

    // The worker and its pending UI result share a reservation. The UI thread
    // owns the slot, so a dropped callback releases capacity without a callback
    // into the document, even after cancellation or shutdown.
    class TileBufferSlot
    {
    public:
        struct Reservation
        {
            PageBitmapCacheKey key;
            std::size_t bufferBytes{};
        };
        using Ticket = std::shared_ptr<Reservation const>;

        Ticket TryReserve(PageBitmapCacheKey const& key, PixmapBounds bounds)
        {
            const auto bytes = RasterBufferBytes(bounds);
            if (!m_pending.expired() || !bytes || !FitsTileBuffer(key, bounds)) { return {}; }
            auto ticket = std::make_shared<Reservation>(Reservation{ key, bytes });
            m_pending = ticket;
            return ticket;
        }

        Ticket Pending() const noexcept { return m_pending.lock(); }

    private:
        std::weak_ptr<Reservation const> m_pending;
    };
}
