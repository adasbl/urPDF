#include "pch.h"

#include "Printing/PrintController.h"
#include "Pdf/MuPdfRuntime.h"
#include "Rendering/MuPdfWorkQueue.h"

#include <wil/resource.h>

namespace winrt::urPDF::implementation
{
    bool PrintController::IsCancelling() const noexcept
    {
        return m_cancelled && m_cancelled->load(std::memory_order_acquire);
    }

    bool PrintController::Start(urpdf::PrintJobInput input, std::shared_ptr<urpdf::MuPdfRuntime> runtime,
        winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher,
        std::shared_ptr<std::atomic<bool>> windowCancelled, urpdf::PrintProgress progress, Completion completed,
        std::optional<urpdf::GdiPrintSettings> settings)
    {
        if (IsActive() || windowCancelled->load(std::memory_order_acquire)) { return false; }
        auto cancelled = std::make_shared<std::atomic<bool>>(false);
        m_cancelled = cancelled;
        auto clearActive = wil::scope_exit([this] { Finish(); });

        if (!settings) { settings = urpdf::ShowGdiPrintDialog(input); }
        if (!settings || cancelled->load(std::memory_order_acquire)) { return false; }
        auto registration = runtime->Work().TryRegister();
        if (!registration) { return false; }

        QueueMuPdfWork(std::move(registration),
            [runtime = std::move(runtime), input = std::move(input), settings = std::move(*settings), cancelled,
                dispatcher, progress = std::move(progress)]
            {
                urpdf::SpoolGdiPrintJob(*runtime, input, settings, *cancelled,
                    [&](int page, int total)
                    {
                        TryPublishResult(dispatcher, cancelled, [progress, page, total] { progress(page, total); });
                    });
                return !cancelled->load(std::memory_order_acquire);
            },
            [dispatcher, windowCancelled, cancelled, completed = std::move(completed)](
                std::optional<bool>, std::exception_ptr error)
            {
                if (cancelled->load(std::memory_order_acquire)) { error = nullptr; }
                TryPublishResult(dispatcher, windowCancelled, [completed, error] { completed(error); });
            });
        clearActive.release();
        return true;
    }

    void PrintController::Cancel() noexcept
    {
        if (m_cancelled) { m_cancelled->store(true, std::memory_order_release); }
    }
}
