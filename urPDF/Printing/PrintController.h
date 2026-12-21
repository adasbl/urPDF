#pragma once

#include "Printing/GdiPrintJob.h"

#include <winrt/Microsoft.UI.Dispatching.h>

#include <exception>

namespace winrt::urPDF::implementation
{
    class PrintController final
    {
    public:
        using Completion = std::function<void(std::exception_ptr)>;

        bool IsActive() const noexcept { return m_cancelled != nullptr; }
        bool IsCancelling() const noexcept;

        bool Start(urpdf::PrintJobInput input, std::shared_ptr<urpdf::MuPdfRuntime> runtime,
            winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher,
            std::shared_ptr<std::atomic<bool>> windowCancelled, urpdf::PrintProgress progress, Completion completed,
            std::optional<urpdf::GdiPrintSettings> settings = std::nullopt);

        void Cancel() noexcept;
        void Finish() noexcept { m_cancelled.reset(); }

    private:
        std::shared_ptr<std::atomic<bool>> m_cancelled;
    };
}
