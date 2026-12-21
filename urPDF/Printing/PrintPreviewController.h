#pragma once
#include "Printing/PrintRasterizer.h"
#include "Printing/PrinterConfiguration.h"
#include <array>
#include <functional>
#include "Core/PreviewQueue.h"
#include <winrt/Microsoft.UI.Dispatching.h>

namespace winrt::urPDF::implementation
{
    struct PreviewRequest
    {
        int page;
        urpdf::PrintScale scale;
        bool gray;
        int width, height;
        std::array<urpdf::PrintDeviceMetrics, 2> metrics;
        std::array<bool, 2> estimated;
        std::shared_ptr<urpdf::AutoPaperResolver> autoPaper;
        bool operator==(PreviewRequest const&) const = default;
    };

    struct PreviewImage
    {
        urpdf::PreviewLayout layout;
        bool estimated;
        std::vector<uint8_t> pixels;
        std::wstring paperName;
    };

    // The dispatcher owns scheduling state. Only the single active worker touches the PDF.
    class PrintPreviewController : public std::enable_shared_from_this<PrintPreviewController>
    {
    public:
        PrintPreviewController(std::shared_ptr<urpdf::MuPdfRuntime> runtime, std::string path, int count,
            Microsoft::UI::Dispatching::DispatcherQueue dispatcher, std::function<void(PreviewImage*)> show);
        bool Matches(PreviewRequest const& r) const { return m_queue.Matches(r); }
        void Request(PreviewRequest request);
        void Clear();
        void Close();
    private:
        void Start();
        PreviewImage Render(PreviewRequest const& request);
        std::shared_ptr<urpdf::MuPdfRuntime> m_runtime;
        std::string m_path;
        int m_count;
        Microsoft::UI::Dispatching::DispatcherQueue m_dispatcher;
        std::function<void(PreviewImage*)> m_show;
        std::shared_ptr<std::atomic<bool>> m_closed = std::make_shared<std::atomic<bool>>(false);
        urpdf::PreviewQueue<PreviewRequest> m_queue;
        std::unique_ptr<urpdf::PrintRasterDocument> m_document;
        std::unique_ptr<urpdf::PrintRasterPage> m_page;
        int m_number{};
    };
}
