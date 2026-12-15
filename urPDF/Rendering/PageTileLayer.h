#pragma once

#include "Core/PageTileGeometry.h"
#include "Rendering/PageRenderTypes.h"

#include <unordered_map>
#include <vector>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

namespace winrt::urPDF::implementation
{
    class PageBitmapCache;

    // One pool per window. Detached images never own bitmap sources.
    class PageTileLayer
    {
        using Canvas = winrt::Microsoft::UI::Xaml::Controls::Canvas;
        using Image = winrt::Microsoft::UI::Xaml::Controls::Image;
        using Key = urpdf::PageBitmapCacheKey;

    public:
        // Clip the previous scale to the current viewport while its successor loads.
        void ProtectPrevious(urpdf::BitmapView& cacheView,
            std::unordered_map<int, urpdf::LayoutViewport> const& visiblePages);
        void Retain(urpdf::BitmapView const& view);
        void ReleaseEvicted(PageBitmapCache const& cache);
        std::size_t UncachedBytes(PageBitmapCache const& cache) const;
        void Shutdown() noexcept;
        void Release(Canvas const& canvas);
        bool Attached(Key const& key) const { return m_active.contains(key); }
        void Present(Canvas const& canvas, Key const& key, urpdf::PageTileGeometry const& geometry,
            TileBitmap const& bitmap);
        std::size_t ActiveCount() const noexcept { return m_active.size(); }
        std::size_t PooledCount() const noexcept { return m_pool.size(); }

    private:
        void Recycle(Image const& image);
        std::unordered_map<Key, Image, urpdf::PageBitmapCacheKeyHash> m_active;
        std::vector<Image> m_pool;
    };
}
