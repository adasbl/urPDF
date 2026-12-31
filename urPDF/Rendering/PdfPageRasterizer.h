#pragma once

// Project
#include "Rendering/PdfPixmap.h"
#include "Rendering/PageRenderTypes.h"
#include "Core/PageRenderQueue.h"
#include "Core/TileBufferSlot.h"

// Standard C++
#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace winrt::urPDF::implementation
{
    class PdfDocumentSession;
    class PageBitmapCache;

    struct SoftwareTileBitmap
    {
        winrt::Windows::Graphics::Imaging::SoftwareBitmap source{ nullptr };
        urpdf::PixmapBounds bounds{};
        // Keep the reservation until the UI has consumed or discarded the copy.
        urpdf::TileBufferSlot::Ticket reservation;
        double queueMs{}, renderMs{}, copyMs{};
        bool recordedList{};
    };

    // Called on the UI thread. Completion runs on the worker, with no native
    // document resources in the result. A false return means no work was queued.
    bool QueuePageTileRender(std::shared_ptr<PdfDocumentSession> const& session,
        urpdf::PageRenderQueue::Ticket const& job, std::shared_ptr<std::atomic<bool>> const& workCancelled,
        PageBitmapCache& cache, urpdf::PixmapBounds bounds, bool measure,
        std::function<void(std::optional<SoftwareTileBitmap>, std::exception_ptr)> complete);

    winrt::Windows::Graphics::Imaging::SoftwareBitmap RenderThumbnail(PdfDocumentSession& session,
        int index, fz_rect bounds, int rotation, std::atomic<bool> const& cancel);

    std::optional<SoftwarePageBitmap> RenderPageToSoftwareBitmap(
        fz_context* ctx,
        fz_document* doc,
        int pageIndex,
        fz_rect pageBounds,
        int renderScaleBucket,
        int rotation, double* copyMs = nullptr);
    // Renders an opaque page at up to requestedScale, reduced to fit the bitmap limits.
    // Returns an empty buffer when the page cannot be rendered.
    std::vector<std::uint8_t> RenderPagePng(
        fz_context* ctx,
        fz_document* doc,
        int pageIndex,
        fz_rect pageBounds,
        int rotation,
        double requestedScale);
}
