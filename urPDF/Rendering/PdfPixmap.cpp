#include "Rendering/PdfPixmap.h"
#include "Rendering/PageRasterBounds.h"

#include <utility>

namespace winrt::urPDF::implementation
{
    int NormalizeRotation(int rotation) noexcept
    {
        rotation %= 360;
        return rotation < 0 ? rotation + 360 : rotation;
    }

    bool TryPageRasterBounds(fz_rect pageBounds, int rotation, int bucket, fz_matrix& transform, fz_irect& bbox)
    {
        if (!MeasurePageRaster(pageBounds, rotation, bucket, transform, bbox)) { return false; }
        const std::int64_t width = static_cast<std::int64_t>(bbox.x1) - bbox.x0;
        const std::int64_t height = static_cast<std::int64_t>(bbox.y1) - bbox.y0;
        std::size_t bufferBytes = 0;
        return urpdf::TryBitmapBufferSize(width, height, bufferBytes);
    }

    int LimitedPageRenderScaleBucket(fz_rect pageBounds, int rotation, double requestedScale)
    {
        if (!ValidPageBounds(pageBounds)) { return 0; }
        const int bucket = urpdf::SelectLimitedRenderScaleBucket(urpdf::RenderScaleBucket(requestedScale), [&](int candidate)
            {
                fz_matrix transform;
                fz_irect bbox;
                return TryPageRasterBounds(pageBounds, rotation, candidate, transform, bbox);
            }, urpdf::MinRasterBucket);
        fz_matrix transform;
        fz_irect bbox;
        return TryPageRasterBounds(pageBounds, rotation, bucket, transform, bbox) ? bucket : 0;
    }

    PdfTilePage::PdfTilePage(std::shared_ptr<urpdf::MuPdfRuntime> runtime, int pageIndex)
        : m_runtime(std::move(runtime)), m_context(m_runtime->CloneContext()), m_pageIndex(pageIndex)
    {
    }

    PdfTilePage::~PdfTilePage()
    {
        fz_drop_display_list(m_context.get(), m_list);
    }

    bool PdfTilePage::Record(fz_document* document)
    {
        if (m_list) { return true; }
        if (!document || m_pageIndex < 0) { return false; }
        auto* ctx = m_context.get();
        fz_page* page = nullptr;
        fz_device* device = nullptr;
        fz_display_list* list = nullptr;
        fz_var(page);
        fz_var(device);
        fz_var(list);
        fz_try(ctx)
        {
            page = fz_load_page(ctx, document, m_pageIndex);
            m_bounds = fz_bound_page(ctx, page);
            list = fz_new_display_list(ctx, m_bounds);
            device = fz_new_list_device(ctx, list);
            fz_run_page(ctx, page, device, fz_identity, nullptr);
            fz_close_device(ctx, device);
        }
        fz_always(ctx)
        {
            fz_drop_device(ctx, device);
            fz_drop_page(ctx, page);
        }
        fz_catch(ctx)
        {
            fz_drop_display_list(ctx, list);
            fz_report_error(ctx);
            return false;
        }
        m_list = list;
        m_recorded.store(true, std::memory_order_relaxed);
        return true;
    }

    std::shared_ptr<PdfTilePage> PageDisplayListCache::Acquire(
        std::shared_ptr<urpdf::MuPdfRuntime> const& runtime, int pageIndex)
    {
        if (const auto found = m_pages.find(pageIndex); found != m_pages.end()) { return found->second; }
        auto page = std::make_shared<PdfTilePage>(runtime, pageIndex);
        m_pages.emplace(pageIndex, page);
        return page;
    }

    void PageDisplayListCache::Retain(int first, int last) noexcept
    {
        std::erase_if(m_pages, [=](auto const& entry) { return entry.first < first || entry.first > last; });
    }

    std::size_t PageDisplayListCache::RecordedCount() const noexcept
    {
        return static_cast<std::size_t>(std::count_if(m_pages.begin(), m_pages.end(),
            [](auto const& entry) { return entry.second->IsRecorded(); }));
    }

    static fz_pixmap* DrawPixmap(fz_context* ctx, fz_document* doc, int pageIndex,
        fz_display_list* list, fz_matrix transform, fz_irect bbox)
    {
        fz_page* page = nullptr;
        fz_device* dev = nullptr;
        fz_pixmap* pix = nullptr;

        fz_var(page);
        fz_var(dev);
        fz_var(pix);

        fz_try(ctx)
        {
            if (!list) { page = fz_load_page(ctx, doc, pageIndex); }
            pix = fz_new_pixmap_with_bbox(ctx, fz_device_bgr(ctx), bbox, nullptr, 1);
            fz_clear_pixmap_with_value(ctx, pix, 255);
            dev = fz_new_draw_device(ctx, fz_identity, pix);
            if (list) { fz_run_display_list(ctx, list, dev, transform, fz_rect_from_irect(bbox), nullptr); }
            else { fz_run_page(ctx, page, dev, transform, nullptr); }
            fz_close_device(ctx, dev);
        }
        fz_always(ctx)
        {
            fz_drop_device(ctx, dev);
            fz_drop_page(ctx, page);
        }
        fz_catch(ctx)
        {
            fz_drop_pixmap(ctx, pix);
            fz_report_error(ctx);
            pix = nullptr;
        }

        return pix;
    }

    fz_pixmap* PdfTilePage::Render(fz_context* context, int bucket, int rotation, urpdf::PixmapBounds tile) const
    {
        fz_matrix transform;
        fz_irect page;
        if (!m_list || !MeasurePageRaster(m_bounds, rotation, bucket, transform, page)) { return nullptr; }
        // Intersect in absolute raster coordinates. The pixmap origin handles
        // translation, including negative origins after a quarter turn.
        const fz_irect box{ (std::max)(page.x0, tile.x0), (std::max)(page.y0, tile.y0),
            (std::min)(page.x1, tile.x1), (std::min)(page.y1, tile.y1) };
        if (!urpdf::FitsPageBitmap({ box.x0, box.y0, box.x1, box.y1 }, urpdf::MaxBitmapPixels)) { return nullptr; }
        return DrawPixmap(context, nullptr, 0, m_list, transform, box);
    }

    fz_pixmap* RenderPagePixmap(fz_context* ctx, fz_document* doc, int pageIndex, fz_rect pageBounds, int bucket, int rotation,
        urpdf::PageRasterGeometry& geometry)
    {
        fz_matrix transform;
        fz_irect bbox;
        if (!TryPageRasterBounds(pageBounds, rotation, bucket, transform, bbox)) { return nullptr; }
        auto* pix = DrawPixmap(ctx, doc, pageIndex, nullptr, transform, bbox);
        if (pix)
        {
            geometry = { { pageBounds.x0, pageBounds.y0, pageBounds.x1, pageBounds.y1 },
                { transform.a, transform.b, transform.c, transform.d, transform.e, transform.f },
                { bbox.x0, bbox.y0, bbox.x1, bbox.y1 },
                { fz_pixmap_width(ctx, pix), fz_pixmap_height(ctx, pix) } };
        }
        return pix;
    }
}
