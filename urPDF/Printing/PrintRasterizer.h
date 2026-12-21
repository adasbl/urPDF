#pragma once

#include "Core/PrintLayout.h"
#include "Pdf/MuPdfRuntime.h"

#include <memory>
#include <string>

namespace urpdf
{
    struct PrintPixmapDeleter
    {
        fz_context* context;
        void operator()(fz_pixmap* pixmap) const noexcept { fz_drop_pixmap(context, pixmap); }
    };

    using PrintPixmap = std::unique_ptr<fz_pixmap, PrintPixmapDeleter>;

    // Both the page and its bands use the print document's context.
    class PrintRasterPage final
    {
    public:
        ~PrintRasterPage();
        PrintRasterPage(PrintRasterPage const&) = delete;
        PrintRasterPage& operator=(PrintRasterPage const&) = delete;

        PrintPageBounds const& Bounds() const noexcept { return m_bounds; }
        PrintPixmap RenderBand(PrintPageLayout const& layout, PrintBand band, bool grayscale = false) const;

    private:
        friend class PrintRasterDocument;
        PrintRasterPage(fz_context* context, fz_display_list* displayList, PrintPageBounds bounds) noexcept;
        fz_context* m_context;
        fz_display_list* m_displayList;
        PrintPageBounds m_bounds;
    };

    class PrintRasterDocument final
    {
    public:
        PrintRasterDocument(MuPdfRuntime& runtime, std::string const& documentPath);
        ~PrintRasterDocument();
        PrintRasterDocument(PrintRasterDocument const&) = delete;
        PrintRasterDocument& operator=(PrintRasterDocument const&) = delete;

        int PageCount() const;
        PrintRasterPage LoadPage(int pageNumber) const;

    private:
        MuPdfRuntime::Context m_context;
        fz_document* m_document;
    };
}
