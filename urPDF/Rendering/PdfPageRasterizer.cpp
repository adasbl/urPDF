#include "pch.h"

// Corresponding
#include "Rendering/PdfPageRasterizer.h"

// Project
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PageBitmapCache.h"
#include "Rendering/PdfDocumentSession.h"

// Standard C++
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

// Windows SDK / WinRT
#include <MemoryBuffer.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>

namespace foundation = winrt::Windows::Foundation;
namespace graphics   = winrt::Windows::Graphics::Imaging;

namespace winrt::urPDF::implementation
{
    static graphics::SoftwareBitmap CopyAndDropPixmap(fz_context* ctx, fz_pixmap* pix)
    {
        graphics::SoftwareBitmap bitmap{ nullptr };
        if (pix)
        {
            const int width = fz_pixmap_width(ctx, pix);
            const int height = fz_pixmap_height(ctx, pix);
            const auto sourceStride = fz_pixmap_stride(ctx, pix);
            const unsigned char* samples = fz_pixmap_samples(ctx, pix);

            std::size_t bytes{};
            if (!samples || fz_pixmap_components(ctx, pix) != 4
                || !urpdf::TryBitmapBufferSize(width, height, bytes) || sourceStride < width * 4)
            {
                fz_drop_pixmap(ctx, pix);
                return nullptr;
            }

            try
            {
                bitmap = graphics::SoftwareBitmap(graphics::BitmapPixelFormat::Bgra8, width, height, graphics::BitmapAlphaMode::Premultiplied);
                graphics::BitmapBuffer buffer = bitmap.LockBuffer(graphics::BitmapBufferAccessMode::Write);
                const graphics::BitmapPlaneDescription plane = buffer.GetPlaneDescription(0);
                foundation::IMemoryBufferReference reference = buffer.CreateReference();
                uint8_t* data = reference.data();

                const std::size_t rowBytes = static_cast<std::size_t>(width) * 4;
                if (!data || plane.StartIndex < 0 || plane.Stride < width * 4
                    || std::uint64_t(plane.StartIndex) + std::uint64_t(height - 1) * plane.Stride + rowBytes > reference.Capacity())
                {
                    throw winrt::hresult_invalid_argument();
                }
                for (int y = 0; y < height; ++y)
                {
                    std::memcpy(data + plane.StartIndex + static_cast<std::size_t>(y) * plane.Stride, samples + static_cast<std::size_t>(y) * sourceStride, rowBytes);
                }
                reference.Close();
                buffer.Close();
            }
            catch (...)
            {
                bitmap = nullptr;
            }

            fz_drop_pixmap(ctx, pix);
        }

        return bitmap;
    }

    bool QueuePageTileRender(std::shared_ptr<PdfDocumentSession> const& session,
        urpdf::PageRenderQueue::Ticket const& job, std::shared_ptr<std::atomic<bool>> const& workCancelled,
        PageBitmapCache& cache, urpdf::PixmapBounds bounds, bool measure,
        std::function<void(std::optional<SoftwareTileBitmap>, std::exception_ptr)> complete)
    {
        if (!session || !session->m_runtime || !job || !workCancelled || !complete) { return false; }
        const auto cancelled = [session, job, workCancelled]
        {
            return workCancelled->load() || job->cancelled->load()
                || job->generation != session->m_renderGeneration.load();
        };
        const auto& key = job->key;
        if (cancelled() || key.documentId != session->m_documentId || key.pageIndex < 0
            || key.pageIndex >= session->m_pagecount) { return false; }
        auto ticket = cache.TryReserveTile(key, bounds);
        if (!ticket) { return false; }
        auto registration = session->m_runtime->Work().TryRegister();
        if (!registration) { return false; }
        auto page = session->m_tilePages.Acquire(session->m_runtime, key.pageIndex);
        QueueMuPdfWork(std::move(registration),
            [session, cancelled, page = std::move(page), ticket = std::move(ticket), bounds,
                measure, queued = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}]
            {
                using Clock = std::chrono::steady_clock;
                using Millis = std::chrono::duration<double, std::milli>;
                SoftwareTileBitmap result;
                page->WithDisplayList(session->m_documentMutex, session->m_doc, cancelled,
                    [&](fz_context* context, bool recorded, Clock::time_point start)
                    {
                        if (measure) { result.queueMs = Millis(start - queued).count(); }
                        result.recordedList = recorded;
                        auto* pix = page->Render(context, ticket->key.renderScaleBucket, ticket->key.rotation, bounds);
                        const auto rendered = measure ? Clock::now() : start;
                        if (measure) { result.renderMs = Millis(rendered - start).count(); }
                        if (!pix) { return; }
                        const auto box = fz_pixmap_bbox(context, pix);
                        result.bounds = { box.x0, box.y0, box.x1, box.y1 };
                        if (cancelled()) { fz_drop_pixmap(context, pix); return; }
                        result.source = CopyAndDropPixmap(context, pix);
                        if (measure) { result.copyMs = Millis(Clock::now() - rendered).count(); }
                        if (result.source) { result.reservation = ticket; }
                    }, measure);
                // Keep the cost and bounds even when this work became obsolete.
                if (cancelled())
                {
                    result.source = nullptr;
                    result.reservation.reset();
                }
                return result;
            }, std::move(complete));
        return true;
    }

    graphics::SoftwareBitmap RenderThumbnail(PdfDocumentSession& session,
        int index, fz_rect bounds, int rotation, std::atomic<bool> const& cancel)
    {
        const double size = (std::max)(bounds.x1 - bounds.x0, bounds.y1 - bounds.y0);
        if (!(size > 0) || cancel.load()) { return nullptr; }
        const int bucket = LimitedPageRenderScaleBucket(bounds, rotation, 440.0 / size);
        fz_matrix transform;
        fz_irect box;
        if (!TryPageRasterBounds(bounds, rotation, bucket, transform, box)) { return nullptr; }

        // Record under the document lock, then rasterize and copy independently.
        // Do not retain display lists for every page visited in the sidebar.
        PdfTilePage page(session.m_runtime, index);
        graphics::SoftwareBitmap bitmap{ nullptr };
        page.WithDisplayList(session.m_documentMutex, session.m_doc, [&] { return cancel.load(); },
            [&](fz_context* ctx, bool, auto)
            {
                auto pix = page.Render(ctx, bucket, rotation, { box.x0, box.y0, box.x1, box.y1 });
                if (cancel.load()) { fz_drop_pixmap(ctx, pix); return; }
                bitmap = CopyAndDropPixmap(ctx, pix);
            });
        return bitmap;
    }

    std::optional<SoftwarePageBitmap> RenderPageToSoftwareBitmap(
        fz_context* ctx, fz_document* doc, int pageIndex, fz_rect pageBounds, int renderScaleBucket, int rotation, double* copyMs)
    {
        urpdf::PageRasterGeometry geometry;
        auto pix = RenderPagePixmap(ctx, doc, pageIndex, pageBounds, renderScaleBucket, rotation, geometry);
        const auto start = copyMs ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        auto bitmap = CopyAndDropPixmap(ctx, pix);
        if (copyMs) { *copyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); }
        if (!bitmap) { return std::nullopt; }
        return SoftwarePageBitmap{ bitmap, geometry };
    }

    std::vector<std::uint8_t> RenderPagePng(
        fz_context* ctx, fz_document* doc, int pageIndex, fz_rect pageBounds, int rotation, double requestedScale)
    {
        const int bucket = LimitedPageRenderScaleBucket(pageBounds, rotation, requestedScale);
        if (bucket <= 0) { return {}; }
        urpdf::PageRasterGeometry geometry;
        fz_pixmap* pix = RenderPagePixmap(ctx, doc, pageIndex, pageBounds, bucket, rotation, geometry);
        if (!pix) { return {}; }

        fz_pixmap* rgb = nullptr;
        fz_buffer* buffer = nullptr;
        fz_var(rgb);
        fz_var(buffer);
        fz_try(ctx)
        {
            rgb = fz_convert_pixmap(ctx, pix, fz_device_rgb(ctx), nullptr, nullptr, fz_default_color_params, 0);
            buffer = fz_new_buffer_from_pixmap_as_png(ctx, rgb, fz_default_color_params);
        }
        fz_always(ctx)
        {
            fz_drop_pixmap(ctx, rgb);
            fz_drop_pixmap(ctx, pix);
        }
        fz_catch(ctx)
        {
            fz_report_error(ctx);
            return {};
        }

        const auto drop = [ctx](fz_buffer* value) { fz_drop_buffer(ctx, value); };
        std::unique_ptr<fz_buffer, decltype(drop)> owned(buffer, drop);
        unsigned char* data = nullptr;
        const std::size_t size = fz_buffer_storage(ctx, owned.get(), &data);
        if (!data || size == 0) { return {}; }
        return std::vector<std::uint8_t>(data, data + size);
    }
}
