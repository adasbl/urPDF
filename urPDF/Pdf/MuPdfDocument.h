#pragma once

#include "Core/PageLinks.h"
#include "Core/PageSearch.h"
#include "Core/PageText.h"

extern "C" {
#include <mupdf/fitz.h>
}

#include <cstdint>
#include <string>
#include <vector>

namespace urpdf
{
    struct OutlineEntry
    {
        std::string title;
        int pageNumber{}; // One-based, zero for headings without a local destination.
        float x{}, y{};
        int depth{};
        bool expanded{};
    };

    std::vector<OutlineEntry> CollectOutline(fz_context* ctx, fz_document* document, int pageCount);

    // Each helper keeps MuPDF's longjmp-based exceptions inside its own frame, away from
    // C++ owners, and reports errors as std::runtime_error.
    // The caller must hold exclusive access to the document.
    fz_document* OpenPdfDocument(fz_context* ctx, char const* utf8Path);
    int CountDocumentPages(fz_context* ctx, fz_document* document);
    std::vector<fz_rect> CollectPageBounds(fz_context* ctx, fz_document* document, int pageCount);
    std::vector<PageLink> CollectPageLinks(fz_context* ctx, fz_document* document, int pageIndex);
    PageText LoadPageText(fz_context* ctx, fz_document* document, int pageIndex);
    std::vector<SearchMatch> SearchPage(fz_context* ctx, fz_document* document, int pageIndex, char const* utf8Needle);
    std::vector<std::uint8_t> ExtractPageImagePng(fz_context* ctx, fz_document* document, int pageIndex, std::uint32_t imageIndex);
}
