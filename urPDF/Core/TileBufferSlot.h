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

    // The worker and its pending UI result share a reservation. The UI thread
    // owns the slot, so a dropped callback releases capacity without a callback
    // into the document, even after cancellation or shutdown.
    class TileBufferSlot
    {
    public:
        struct Reservation
        {
            PageBitmapCacheKey key;
            std::size_t bufferBytes;
        };
        using Ticket = std::shared_ptr<Reservation const>;

        Ticket TryReserve(PageBitmapCacheKey const& key, PixmapBounds bounds)
        {
            const auto bytes = RasterBufferBytes(bounds);
            const auto extent = key.side + 2LL * key.overlap;
            if (!m_pending.expired() || !bytes || key.kind != PageBitmapKind::tile
                || key.side <= 0 || key.overlap < 0 || key.column < 0 || key.row < 0
                || static_cast<std::int64_t>(bounds.x1) - bounds.x0 > extent
                || static_cast<std::int64_t>(bounds.y1) - bounds.y0 > extent) { return {}; }
            auto ticket = std::make_shared<Reservation>(Reservation{ key, bytes });
            m_pending = ticket;
            return ticket;
        }

        Ticket Pending() const noexcept { return m_pending.lock(); }

    private:
        std::weak_ptr<Reservation const> m_pending;
    };
}
