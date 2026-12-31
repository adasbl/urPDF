#pragma once

// Project
#include "Core/DocumentViewState.h"
#include "Core/PageImages.h"
#include "Core/PageLinks.h"
#include "Core/PageSearch.h"
#include "Core/PageText.h"
#include "Pdf/MuPdfRuntime.h"
#include "Pdf/MuPdfDocument.h"
#include "Rendering/PageRenderTypes.h"
#include "Rendering/PdfPixmap.h"

// External libraries
extern "C" {
#include <mupdf/fitz.h>
}

// Standard C++
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// Windows SDK / WinRT
#include <winrt/base.h>

namespace winrt::urPDF::implementation
{
    class PdfDocumentSession
    {
    public:
        PdfDocumentSession(std::shared_ptr<urpdf::MuPdfRuntime> runtime, std::string documentPath);
        ~PdfDocumentSession();

        PdfDocumentSession(PdfDocumentSession const&) = delete;
        PdfDocumentSession& operator=(PdfDocumentSession const&) = delete;

        void OpenDocument();
        void CancelActiveSearch() noexcept;
        void ResetSearchSession() noexcept;
        void CancelWork(bool clearBitmaps = true) noexcept;

        winrt::hstring m_openedFilePath;
        winrt::hstring m_fileName = L"unknown";
        std::vector<PageSlot> m_renderedPages;
        std::vector<urpdf::PageLinksSlot> m_pageLinks;
        std::vector<urpdf::PageTextSlot> m_pageText;
        std::optional<urpdf::TextSelection> m_textSelection;
        std::optional<urpdf::PendingTextPosition> m_pendingTextAnchor;
        std::optional<urpdf::PendingTextPosition> m_pendingTextFocus;
        std::optional<urpdf::WordSelectionPoints> m_wordSelectionPoints;
        std::optional<urpdf::PageImageSelection> m_selectedImage;
        std::optional<urpdf::PendingTextPosition> m_pendingImageClick;
        std::shared_ptr<std::vector<urpdf::OutlineEntry> const> m_outline;
        urpdf::DocumentSearchState m_search;
        std::shared_ptr<std::atomic<bool>> m_searchCancelled;
        bool m_searchBarOpen{ false };
        std::wstring m_searchDraftQuery;
        int32_t m_currentPageIndex = { 1 };
        urpdf::DocumentViewState m_viewState{};
        std::optional<urpdf::PageFitMode> m_activeFit;
        bool m_hasViewAnchor{ false };
        double m_renderZoom{ 1.0 };
        // Layout DIPs per unscaled DIP; see urpdf::CalculateBaseLayoutScale.
        double m_baseLayoutScale{ 1.0 };
        std::atomic<std::uint64_t> m_renderGeneration{ 0 };

        std::shared_ptr<urpdf::MuPdfRuntime> m_runtime;
        urpdf::MuPdfRuntime::Context m_ctx;
        PageDisplayListCache m_tilePages;
        std::mutex m_documentMutex;
        std::string m_documentPath;
        fz_document* m_doc{ nullptr };
        int m_pagecount{ 0 };
        bool m_layoutLoaded{ false };
        std::vector<fz_rect> m_pageBounds;
        std::uint64_t m_documentId{ 0 };
        DocumentRenderMetrics m_renderMetrics;

        int32_t m_retainedPageFirst{ 0 };
        int32_t m_retainedPageLast{ -1 };
    };
}
