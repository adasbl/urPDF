#pragma once

#include "Core/PageCoordinateGeometry.h"
#include "Core/PdfRenderScale.h"
#include "Pdf/MuPdfRuntime.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

extern "C" {
#include <mupdf/fitz.h>
}

namespace winrt::urPDF::implementation
{
    // Workers share one immutable recording and lease its context exclusively.
    // The UI can observe publication and evict its reference without waiting.
    class PdfTilePage final
    {
    public:
        PdfTilePage(std::shared_ptr<urpdf::MuPdfRuntime> runtime, int pageIndex);
        ~PdfTilePage();
        PdfTilePage(PdfTilePage const&) = delete;
        PdfTilePage& operator=(PdfTilePage const&) = delete;

        bool IsRecorded() const noexcept { return m_recorded.load(std::memory_order_acquire); }

        // Worker only. Take the page lock before the document lock, never the reverse.
        // Consume and drop the pixmap inside replay, before returning the context.
        template<typename Cancelled, typename Replay>
        bool WithDisplayList(std::mutex& documentMutex, fz_document* document, Cancelled const& cancelled, Replay&& replay,
            bool measure = false)
        {
            if (cancelled()) { return false; }
            std::lock_guard lease(m_contextMutex);
            if (cancelled()) { return false; }
            if (!m_context) { m_context = m_runtime->CloneContext(); }
            const bool record = !IsRecorded();
            std::unique_lock access(documentMutex, std::defer_lock);
            if (record) { access.lock(); }
            if (cancelled()) { return false; }
            const auto start = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            if (record)
            {
                if (!Record(document)) { return false; }
                access.unlock();
                if (cancelled()) { return false; }
            }
            replay(m_context.get(), record, start);
            return true;
        }

        // A separate caller-owned context may also replay a published list.
        // The caller owns the returned pixmap and drops it with the worker context.
        fz_pixmap* Render(fz_context* context, int bucket, int rotation, urpdf::PixmapBounds tile) const;

    private:
        bool Record(fz_document* document);

        std::shared_ptr<urpdf::MuPdfRuntime> m_runtime;
        std::mutex m_contextMutex;
        urpdf::MuPdfRuntime::Context m_context{ nullptr, &fz_drop_context };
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
        using Retire = std::function<void(std::shared_ptr<PdfTilePage>)>;
        explicit PageDisplayListCache(Retire retire = {}) : m_retire(std::move(retire)) {}

        std::shared_ptr<PdfTilePage> Acquire(std::shared_ptr<urpdf::MuPdfRuntime> const& runtime, int pageIndex);
        template<typename IsTiled>
        void Retain(IsTiled isTiled)
        {
            for (auto it = m_pages.begin(); it != m_pages.end();)
            {
                if (isTiled(it->first)) { ++it; continue; }
                auto page = std::move(it->second);
                it = m_pages.erase(it);
                // An in-flight job holds its own reference until the worker finishes.
                if (m_retire && page.use_count() == 1 && page->IsRecorded())
                {
                    // Clear is also called during shutdown. If dispatch fails,
                    // release the reference here instead of escaping a destructor.
                    try { m_retire(std::move(page)); } catch (...) {}
                }
            }
        }
        std::size_t RecordedCount() const noexcept;
        void Clear() noexcept { Retain([](int) { return false; }); }
    private:
        Retire m_retire;
        std::unordered_map<int, std::shared_ptr<PdfTilePage>> m_pages;
    };

    using urpdf::NormalizeRotation;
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
