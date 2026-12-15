#include "pch.h"

// Corresponding
#include "Rendering/PdfDocumentSession.h"

// Project
#include "Pdf/MuPdfDocument.h"
#include "Rendering/MuPdfWorkQueue.h"

// Standard C++
#include <utility>

namespace winrt::urPDF::implementation
{
    PdfDocumentSession::PdfDocumentSession(std::shared_ptr<urpdf::MuPdfRuntime> runtime, std::string documentPath)
        : m_runtime(std::move(runtime)), m_ctx(m_runtime->CloneContext()),
          m_tilePages([runtime = m_runtime](std::shared_ptr<PdfTilePage> page)
          {
              // Dropping a dense vector list can take several milliseconds. The
              // cleanup job owns no document or UI state and needs no dispatcher.
              auto registration = runtime->Work().TryRegister();
              if (!registration) { return; }
              QueueMuPdfWork(std::move(registration),
                  [page = std::move(page)]() mutable { page.reset(); return true; },
                  [](auto, std::exception_ptr) {});
          }),
          m_documentPath(std::move(documentPath))
    {
    }

    PdfDocumentSession::~PdfDocumentSession()
    {
        CancelActiveSearch();
        m_tilePages.Clear();
        fz_drop_document(m_ctx.get(), m_doc);
    }

    void PdfDocumentSession::OpenDocument()
    {
        if (!m_doc)
        {
            m_doc = urpdf::OpenPdfDocument(m_ctx.get(), m_documentPath.c_str());
        }
    }

    void PdfDocumentSession::CancelActiveSearch() noexcept
    {
        if (m_searchCancelled)
        {
            m_searchCancelled->store(true, std::memory_order_release);
            m_searchCancelled.reset();
        }
    }

    void PdfDocumentSession::ResetSearchSession() noexcept
    {
        CancelActiveSearch();
        m_search.Clear();
    }

    void PdfDocumentSession::CancelWork(bool clearBitmaps) noexcept
    {
        CancelActiveSearch();
        ++m_renderGeneration;
        m_tilePages.Clear();
        if (clearBitmaps)
        {
            for (auto& slot : m_renderedPages)
            {
                slot.bitmap.reset();
            }
        }
    }
}
