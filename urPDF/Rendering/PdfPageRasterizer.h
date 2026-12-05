#pragma once

// Project
#include "Core/PageCoordinateGeometry.h"
#include "Rendering/PageRenderTypes.h"

// External libraries
extern "C" {
#include <mupdf/fitz.h>
}

// Standard C++
#include <cstdint>
#include <optional>
#include <vector>

namespace winrt::urPDF::implementation
{
    int NormalizeRotation(int rotation) noexcept;
    bool ValidPageBounds(fz_rect bounds) noexcept;
    bool TryPageRasterBounds(
        fz_rect pageBounds,
        int rotation,
        int bucket,
        fz_matrix& transform,
        fz_irect& bbox,
        bool allowEmpty = false);
    int LimitedPageRenderScaleBucket(fz_rect pageBounds, int rotation, double requestedScale);
    fz_pixmap* RenderPagePixmap(
        fz_context* ctx,
        fz_document* doc,
        int pageIndex,
        fz_rect pageBounds,
        int bucket,
        int rotation,
        urpdf::PageRasterGeometry& geometry);
    std::optional<SoftwarePageBitmap> RenderPageToSoftwareBitmap(
        fz_context* ctx,
        fz_document* doc,
        int pageIndex,
        fz_rect pageBounds,
        int renderScaleBucket,
        int rotation);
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
