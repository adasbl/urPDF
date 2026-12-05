#include "pch.h"

// Corresponding
#include "Rendering/PdfPageRasterizer.h"

// Project
#include "Core/PdfRenderScale.h"

// Standard C++
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>

// Windows SDK / WinRT
#include <MemoryBuffer.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>

namespace foundation = winrt::Windows::Foundation;
namespace graphics   = winrt::Windows::Graphics::Imaging;

namespace winrt::urPDF::implementation
{
    int NormalizeRotation(int rotation) noexcept
    {
        rotation %= 360;
        return rotation < 0 ? rotation + 360 : rotation;
    }

    bool ValidPageBounds(fz_rect bounds) noexcept
    {
        return std::isfinite(bounds.x0) && std::isfinite(bounds.y0) && std::isfinite(bounds.x1) && std::isfinite(bounds.y1)
            && bounds.x1 > bounds.x0 && bounds.y1 > bounds.y0 && !fz_is_infinite_rect(bounds);
    }

    bool TryPageRasterBounds(fz_rect pageBounds, int rotation, int bucket, fz_matrix& transform, fz_irect& bbox, bool allowEmpty)
    {
        if (!ValidPageBounds(pageBounds)) { return false; }
        const double scale = urpdf::RenderScaleForBucket(bucket);
        if (scale <= 0.0 || scale > (std::numeric_limits<float>::max)()) { return false; }
        const float rasterScale = static_cast<float>(scale);
        if (rasterScale == 0.0f) { return allowEmpty; }
        transform = fz_concat(fz_scale(rasterScale, rasterScale), fz_rotate(NormalizeRotation(rotation)));
        const fz_rect rect = fz_transform_rect(pageBounds, transform);
        for (float coordinate : { rect.x0, rect.y0, rect.x1, rect.y1 })
        {
            if (!std::isfinite(coordinate) || coordinate <= static_cast<float>(FZ_MIN_INF_RECT) || coordinate >= static_cast<float>(FZ_MAX_INF_RECT)) { return false; }
        }
        bbox = fz_round_rect(rect);
        if (bbox.x1 == bbox.x0) { ++bbox.x1; }
        if (bbox.y1 == bbox.y0) { ++bbox.y1; }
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
                return TryPageRasterBounds(pageBounds, rotation, candidate, transform, bbox, true);
            });
        fz_matrix transform;
        fz_irect bbox;
        return TryPageRasterBounds(pageBounds, rotation, bucket, transform, bbox) ? bucket : 0;
    }

    fz_pixmap* RenderPagePixmap(fz_context* ctx, fz_document* doc, int pageIndex, fz_rect pageBounds, int bucket, int rotation,
        urpdf::PageRasterGeometry& geometry)
    {
        fz_matrix transform;
        fz_irect bbox;
        if (!TryPageRasterBounds(pageBounds, rotation, bucket, transform, bbox)) { return nullptr; }
        fz_page* page = nullptr;
        fz_device* dev = nullptr;
        fz_pixmap* pix = nullptr;

        fz_var(page);
        fz_var(dev);
        fz_var(pix);

        fz_try(ctx)
        {
            page = fz_load_page(ctx, doc, pageIndex);
            pix = fz_new_pixmap_with_bbox(ctx, fz_device_bgr(ctx), bbox, nullptr, 1);
            fz_clear_pixmap_with_value(ctx, pix, 255);
            dev = fz_new_draw_device(ctx, fz_identity, pix);
            fz_run_page(ctx, page, dev, transform, nullptr);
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

        if (pix)
        {
            geometry = { { pageBounds.x0, pageBounds.y0, pageBounds.x1, pageBounds.y1 },
                { transform.a, transform.b, transform.c, transform.d, transform.e, transform.f },
                { bbox.x0, bbox.y0, bbox.x1, bbox.y1 },
                { fz_pixmap_width(ctx, pix), fz_pixmap_height(ctx, pix) } };
        }
        return pix;
    }

    std::optional<SoftwarePageBitmap> RenderPageToSoftwareBitmap(
        fz_context* ctx, fz_document* doc, int pageIndex, fz_rect pageBounds, int renderScaleBucket, int rotation)
    {
        const double renderScale = urpdf::RenderScaleForBucket(renderScaleBucket);
        if (renderScale <= 0.0) { return std::nullopt; }

        graphics::SoftwareBitmap bitmap{ nullptr };
        urpdf::PageRasterGeometry geometry;
        fz_pixmap* pix = RenderPagePixmap(ctx, doc, pageIndex, pageBounds, renderScaleBucket, rotation, geometry);
        if (pix)
        {
            const int width = fz_pixmap_width(ctx, pix);
            const int height = fz_pixmap_height(ctx, pix);
            const std::size_t sourceStride = static_cast<std::size_t>(fz_pixmap_stride(ctx, pix));
            const unsigned char* samples = fz_pixmap_samples(ctx, pix);

            try
            {
                bitmap = graphics::SoftwareBitmap(graphics::BitmapPixelFormat::Bgra8, width, height, graphics::BitmapAlphaMode::Premultiplied);
                graphics::BitmapBuffer buffer = bitmap.LockBuffer(graphics::BitmapBufferAccessMode::Write);
                const graphics::BitmapPlaneDescription plane = buffer.GetPlaneDescription(0);
                foundation::IMemoryBufferReference reference = buffer.CreateReference();
                uint8_t* data = reference.data();

                const std::size_t rowBytes = static_cast<std::size_t>(width) * 4;
                for (int y = 0; y < height; ++y)
                {
                    std::memcpy(data + plane.StartIndex + static_cast<std::size_t>(y) * plane.Stride, samples + static_cast<std::size_t>(y) * sourceStride, rowBytes);
                }
            }
            catch (...)
            {
                bitmap = nullptr;
            }

            fz_drop_pixmap(ctx, pix);
        }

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
