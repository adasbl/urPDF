#include "Printing/PrintRasterizer.h"
#include "Pdf/MuPdfDocument.h"

#include <mupdf/pdf.h>

#include <cmath>
#include <limits>
#include <stdexcept>

namespace
{
    [[noreturn]] void ThrowMuPdfError(fz_context* context)
    {
        throw std::runtime_error(fz_convert_error(context, nullptr));
    }

    float MatrixValue(double value)
    {
        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
        {
            throw std::invalid_argument("The PDF page is outside the printable coordinate range.");
        }
        return static_cast<float>(value);
    }
}

namespace urpdf
{
    PrintRasterDocument::PrintRasterDocument(MuPdfRuntime& runtime, std::string const& documentPath)
        : m_context(runtime.CloneContext()), m_document(OpenPdfDocument(m_context.get(), documentPath.c_str()))
    {
    }

    PrintRasterDocument::~PrintRasterDocument()
    {
        fz_drop_document(m_context.get(), m_document);
    }

    int PrintRasterDocument::PageCount() const
    {
        return CountDocumentPages(m_context.get(), m_document);
    }

    PrintRasterPage PrintRasterDocument::LoadPage(int pageNumber) const
    {
        const auto context = m_context.get();
        fz_page* page = nullptr;
        fz_device* device = nullptr;
        fz_display_list* displayList = nullptr;
        fz_rect bounds{};
        fz_var(page);
        fz_var(device);
        fz_var(displayList);
        fz_try(context)
        {
            page = fz_load_page(context, m_document, pageNumber - 1);
            bounds = fz_bound_page(context, page);
            displayList = fz_new_display_list(context, bounds);
            device = fz_new_list_device(context, displayList);
            if (const auto pdfPage = pdf_page_from_fz_page(context, page))
            {
                pdf_run_page_with_usage(context, pdfPage, device, fz_identity, "Print", nullptr);
            }
            else
            {
                fz_run_page(context, page, device, fz_identity, nullptr);
            }
            fz_close_device(context, device);
        }
        fz_always(context)
        {
            fz_drop_device(context, device);
            fz_drop_page(context, page);
        }
        fz_catch(context)
        {
            fz_drop_display_list(context, displayList);
            ThrowMuPdfError(context);
        }
        return PrintRasterPage(context, displayList, { bounds.x0, bounds.y0, bounds.x1, bounds.y1 });
    }

    PrintRasterPage::PrintRasterPage(fz_context* context, fz_display_list* displayList, PrintPageBounds bounds) noexcept
        : m_context(context), m_displayList(displayList), m_bounds(bounds)
    {
    }

    PrintRasterPage::~PrintRasterPage()
    {
        fz_drop_display_list(m_context, m_displayList);
    }

    PrintPixmap PrintRasterPage::RenderBand(PrintPageLayout const& layout, PrintBand band, bool grayscale) const
    {
        if (band.top < 0 || band.top >= layout.rasterHeight || band.height <= 0
            || band.height > layout.rasterHeight - band.top || band.height > PrintBandRowLimit(layout.rasterWidth))
        {
            throw std::invalid_argument("Invalid print raster band.");
        }
        const fz_irect box{ 0, band.top, layout.rasterWidth, band.top + band.height };
        const fz_matrix transform{
            MatrixValue(layout.rasterScaleX), 0, 0, MatrixValue(layout.rasterScaleY),
            MatrixValue(layout.rasterTranslateX), MatrixValue(layout.rasterTranslateY)
        };
        fz_pixmap* pixmap = nullptr;
        fz_device* device = nullptr;
        fz_var(pixmap);
        fz_var(device);
        fz_try(m_context)
        {
            // Opaque BGRA maps directly to a 32-bit top-down GDI DIB.
            pixmap = fz_new_pixmap_with_bbox(m_context, grayscale ? fz_device_gray(m_context) : fz_device_bgr(m_context), box, nullptr, 1);
            fz_clear_pixmap_with_value(m_context, pixmap, 255);
            device = fz_new_draw_device(m_context, fz_identity, pixmap);
            fz_run_display_list(m_context, m_displayList, device, transform, fz_rect_from_irect(box), nullptr);
            fz_close_device(m_context, device);
            if (grayscale)
            {
                auto bgra = fz_new_pixmap_with_bbox(m_context, fz_device_bgr(m_context), box, nullptr, 1);
                for (int y = 0; y < pixmap->h; ++y)
                {
                    auto src = pixmap->samples + y * pixmap->stride;
                    auto dst = bgra->samples + y * bgra->stride;
                    for (int x = 0; x < pixmap->w; ++x, src += pixmap->n, dst += 4)
                    {
                        dst[0] = dst[1] = dst[2] = src[0];
                        dst[3] = 255;
                    }
                }
                fz_drop_pixmap(m_context, pixmap);
                pixmap = bgra;
            }
        }
        fz_always(m_context)
        {
            fz_drop_device(m_context, device);
        }
        fz_catch(m_context)
        {
            fz_drop_pixmap(m_context, pixmap);
            ThrowMuPdfError(m_context);
        }
        return PrintPixmap(pixmap, { m_context });
    }
}
