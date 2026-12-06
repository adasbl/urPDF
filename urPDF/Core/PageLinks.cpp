#include "PageLinks.h"

#include <algorithm>
#include <cmath>

namespace urpdf
{
    namespace
    {
        bool IsValidBounds(PdfPageBounds bounds) noexcept
        {
            return std::isfinite(bounds.x0) && std::isfinite(bounds.y0)
                && std::isfinite(bounds.x1) && std::isfinite(bounds.y1)
                && bounds.x0 < bounds.x1 && bounds.y0 < bounds.y1;
        }
    }

    std::optional<PdfPageBounds> TryClipLinkRect(PdfPageBounds rect, PdfPageBounds page) noexcept
    {
        if (!IsValidBounds(rect) || !IsValidBounds(page)) { return std::nullopt; }
        PdfPageBounds clipped{ (std::max)(rect.x0, page.x0), (std::max)(rect.y0, page.y0),
            (std::min)(rect.x1, page.x1), (std::min)(rect.y1, page.y1) };
        return IsValidBounds(clipped) ? std::optional(clipped) : std::nullopt;
    }

    PageLink const* HitTestLink(std::span<PageLink const> links, PdfPagePoint point) noexcept
    {
        if (!std::isfinite(point.x) || !std::isfinite(point.y)) { return nullptr; }
        for (auto it = links.rbegin(); it != links.rend(); ++it)
        {
            if (!IsValidBounds(it->rect)) { continue; }
            if (it->rect.x0 <= point.x && point.x <= it->rect.x1
                && it->rect.y0 <= point.y && point.y <= it->rect.y1)
            {
                return &*it;
            }
        }
        return nullptr;
    }
}
