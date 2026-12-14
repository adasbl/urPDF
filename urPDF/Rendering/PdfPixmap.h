#pragma once

#include "Core/PageCoordinateGeometry.h"
#include "Pdf/MuPdfRuntime.h"

#include <atomic>
#include <unordered_map>

extern "C" {
#include <mupdf/fitz.h>
}

namespace winrt::urPDF::implementation
{
    // One instance per active page. Only the document worker records and
    // replays the list, under the session's document mutex.
    class PdfTilePage final
    {
    public:
        PdfTilePage(std::shared_ptr<urpdf::MuPdfRuntime> runtime, int pageIndex);
        ~PdfTilePage();
        PdfTilePage(PdfTilePage const&) = delete;
        PdfTilePage& operator=(PdfTilePage const&) = delete;

        bool Record(fz_document* document);
        bool IsRecorded() const noexcept { return m_recorded.load(std::memory_order_relaxed); }
        // The caller owns the returned pixmap and drops it with the worker context.
        fz_pixmap* Render(fz_context* context, int bucket, int rotation, urpdf::PixmapBounds tile) const;

    private:
        std::shared_ptr<urpdf::MuPdfRuntime> m_runtime;
        urpdf::MuPdfRuntime::Context m_context;
        int m_pageIndex;
        fz_rect m_bounds{};
        fz_display_list* m_list{};
        std::atomic<bool> m_recorded{ false };
    };

    // UI-thread cache scoped to one document. Jobs hold their own reference
    // so eviction never waits for a render or invalidates its display list.
    class PageDisplayListCache
    {
    public:
        std::shared_ptr<PdfTilePage> Acquire(std::shared_ptr<urpdf::MuPdfRuntime> const& runtime, int pageIndex);
        void Retain(int first, int last) noexcept;
        std::size_t RecordedCount() const noexcept;
        void Clear() noexcept { m_pages.clear(); }
    private:
        std::unordered_map<int, std::shared_ptr<PdfTilePage>> m_pages;
    };

    int NormalizeRotation(int rotation) noexcept;
    bool TryPageRasterBounds(
        fz_rect pageBounds,
        int rotation,
        int bucket,
        fz_matrix& transform,
        fz_irect& bbox);
    int LimitedPageRenderScaleBucket(fz_rect pageBounds, int rotation, double requestedScale);
    fz_pixmap* RenderPagePixmap(
        fz_context* ctx,
        fz_document* doc,
        int pageIndex,
        fz_rect pageBounds,
        int bucket,
        int rotation,
        urpdf::PageRasterGeometry& geometry);
}
