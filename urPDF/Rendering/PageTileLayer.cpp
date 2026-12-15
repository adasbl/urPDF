#include "pch.h"
#include "Rendering/PageTileLayer.h"
#include "Rendering/PageBitmapCache.h"

#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>

namespace winrt::urPDF::implementation
{
    namespace media = winrt::Microsoft::UI::Xaml::Media;
    namespace automation = winrt::Microsoft::UI::Xaml::Automation;

    void PageTileLayer::Recycle(Image const& image)
    {
        image.Source(nullptr);
        if (auto parent = image.Parent().try_as<Canvas>())
        {
            uint32_t index{};
            if (parent.Children().IndexOf(image, index)) { parent.Children().RemoveAt(index); }
        }
        Canvas::SetLeft(image, 0);
        Canvas::SetTop(image, 0);
        image.Width(0);
        image.Height(0);
        image.Clip(nullptr);
        constexpr std::size_t MaxPooledImages = 32;
        if (m_pool.size() < MaxPooledImages) { m_pool.push_back(image); }
    }

    void PageTileLayer::ProtectPrevious(urpdf::BitmapView& cacheView,
        std::unordered_map<int, urpdf::LayoutViewport> const& visiblePages)
    {
        std::erase_if(m_active, [&](auto const& item)
        {
            const auto& [key, image] = item;
            if (auto page = visiblePages.find(key.pageIndex); page != visiblePages.end())
            {
                const auto& view = page->second;
                const auto x = Canvas::GetLeft(image);
                const auto y = Canvas::GetTop(image);
                if (x + image.Width() > view.left && x < view.left + view.width
                    && y + image.Height() > view.top && y < view.top + view.height)
                {
                    // This is cache protection only, never a request to render the old scale.
                    cacheView.insert_or_assign(key, urpdf::BitmapPriority::retainedBitmap);
                    return false;
                }
            }
            Recycle(image);
            return true;
        });
    }

    void PageTileLayer::Retain(urpdf::BitmapView const& view)
    {
        std::erase_if(m_active, [&](auto const& item)
        {
            const auto found = view.find(item.first);
            if (found != view.end() && found->second == urpdf::BitmapPriority::visibleTile) { return false; }
            Recycle(item.second);
            return true;
        });
    }

    std::size_t PageTileLayer::UncachedBytes(PageBitmapCache const& cache) const
    {
        std::size_t bytes{};
        for (auto const& [key, image] : m_active)
        {
            if (cache.Contains(key)) { continue; }
            if (auto bitmap = image.Source().try_as<media::Imaging::WriteableBitmap>())
            {
                bytes += bitmap.PixelBuffer().Capacity();
            }
        }
        return bytes;
    }

    void PageTileLayer::ReleaseEvicted(PageBitmapCache const& cache)
    {
        std::erase_if(m_active, [&](auto const& item)
        {
            if (cache.Contains(item.first)) { return false; }
            Recycle(item.second);
            return true;
        });
    }

    void PageTileLayer::Shutdown() noexcept
    {
        for (auto const& [key, image] : m_active)
        {
            try { Recycle(image); } catch (...) {}
        }
        m_active.clear();
        m_pool.clear();
    }

    void PageTileLayer::Release(Canvas const& canvas)
    {
        std::erase_if(m_active, [&](auto const& item)
        {
            if (auto parent = item.second.Parent(); parent && parent != canvas) { return false; }
            Recycle(item.second);
            return true;
        });
    }

    void PageTileLayer::Present(Canvas const& canvas, Key const& key,
        urpdf::PageTileGeometry const& geometry, TileBitmap const& bitmap)
    {
        const auto placement = urpdf::PlaceTile(geometry, bitmap.bounds);
        if (!placement || !bitmap.source) { return; }
        auto found = m_active.find(key);
        if (found != m_active.end() && found->second.Parent() != canvas)
        {
            Recycle(found->second);
            m_active.erase(found);
            found = m_active.end();
        }

        Image image{ nullptr };
        if (found != m_active.end()) { image = found->second; }
        else if (!m_pool.empty())
        {
            image = m_pool.back();
            m_pool.pop_back();
        }
        else
        {
            image = Image();
            image.IsHitTestVisible(false);
            image.UseLayoutRounding(false);
            image.Stretch(media::Stretch::Fill);
            automation::AutomationProperties::SetAccessibilityView(image, automation::Peers::AccessibilityView::Raw);
        }

        const auto& rect = placement->image;
        const auto& clip = placement->clip;
        if (found == m_active.end() || Canvas::GetLeft(image) != rect.x || Canvas::GetTop(image) != rect.y
            || image.Width() != rect.width || image.Height() != rect.height)
        {
            Canvas::SetLeft(image, rect.x);
            Canvas::SetTop(image, rect.y);
            image.Width(rect.width);
            image.Height(rect.height);
        }
        // Padding can change independently of the outer image rectangle.
        const auto current = image.Clip();
        if (clip.x || clip.y || clip.width != rect.width || clip.height != rect.height)
        {
            const winrt::Windows::Foundation::Rect bounds{ static_cast<float>(clip.x), static_cast<float>(clip.y),
                static_cast<float>(clip.width), static_cast<float>(clip.height) };
            auto mask = current.try_as<media::RectangleGeometry>();
            if (!mask)
            {
                mask = media::RectangleGeometry();
                mask.Rect(bounds);
                image.Clip(mask);
            }
            else if (mask.Rect() != bounds) { mask.Rect(bounds); }
        }
        else if (current) { image.Clip(nullptr); }
        if (image.Source() != bitmap.source) { image.Source(bitmap.source); }
        if (found == m_active.end())
        {
            canvas.Children().Append(image);
            m_active.emplace(key, image);
        }
    }
}
