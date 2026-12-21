#include "pch.h"
#include "Printing/PrintPreviewController.h"
#include "Rendering/MuPdfWorkQueue.h"

namespace winrt::urPDF::implementation
{
    PrintPreviewController::PrintPreviewController(std::shared_ptr<urpdf::MuPdfRuntime> runtime,
        std::string path, int count, Microsoft::UI::Dispatching::DispatcherQueue dispatcher,
        std::function<void(PreviewImage*)> show) :
        m_runtime(std::move(runtime)), m_path(std::move(path)), m_count(count),
        m_dispatcher(dispatcher), m_show(std::move(show)) {}

    void PrintPreviewController::Clear() { m_queue.Clear(); }

    void PrintPreviewController::Close()
    {
        m_closed->store(true);
        Clear();
    }

    void PrintPreviewController::Request(PreviewRequest request)
    {
        if (m_queue.Submit(request)) { Start(); }
    }

    void PrintPreviewController::Start()
    {
        const auto request = m_queue.Latest();
        try
        {
            auto registration = m_runtime->Work().TryRegister();
            if (!registration) { throw hresult_canceled(); }
            auto self = shared_from_this();
            QueueMuPdfWork(std::move(registration),
                [self, request] { return self->Render(request); },
                [self, request](std::optional<PreviewImage> result, std::exception_ptr)
                {
                    TryPublishResult(self->m_dispatcher, self->m_closed,
                        [self, request, result = std::move(result)]() mutable
                        {
                            if (self->m_closed->load()) { return; }
                            using Action = urpdf::PreviewQueue<PreviewRequest>::Action;
                            auto action = self->m_queue.Finish(request, result.has_value());
                            if (action == Action::discard) { return; }
                            if (action == Action::render) { self->Start(); return; }
                            self->m_show(result ? &*result : nullptr);
                        });
                });
        }
        catch (...)
        {
            m_queue.Finish(request, false);
            m_show(nullptr);
        }
    }

    PreviewImage PrintPreviewController::Render(PreviewRequest const& r)
    {
        if (!m_document)
        {
            m_document = std::make_unique<urpdf::PrintRasterDocument>(*m_runtime, m_path);
        }
        if (m_closed->load() || m_document->PageCount() != m_count) { throw hresult_canceled(); }
        if (m_number != r.page)
        {
            m_page.reset(new urpdf::PrintRasterPage(m_document->LoadPage(r.page)));
            m_number = r.page;
        }
        const auto bounds = m_page->Bounds();
        const int i = urpdf::NativePrintOrientation(bounds) == urpdf::PrintOrientation::landscape ? 1 : 0;
        auto paper = r.autoPaper ? r.autoPaper->Resolve(bounds) : nullptr;
        const auto& metrics = paper ? paper->metrics[i] : r.metrics[i];
        const auto layout = urpdf::CalculatePrintPageLayout(bounds, metrics, r.scale);
        PreviewImage image{urpdf::PreviewGeometry(layout, metrics, r.width, r.height),
            paper ? paper->estimated[i] : r.estimated[i], {}, {}};
        if (paper)
        {
            for (auto const& item : paper->papers)
            {
                if (item.id == paper->data().dmPaperSize) { image.paperName = item.name; break; }
            }
        }
        const auto& raster = image.layout.raster;
        if (m_closed->load()) { throw hresult_canceled(); }
        auto band = m_page->RenderBand(raster, {0, raster.rasterHeight}, r.gray);
        image.pixels.assign(band->samples, band->samples + band->stride * band->h);
        return image;
    }
}
