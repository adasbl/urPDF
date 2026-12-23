#include "pch.h"

#include "Printing/PrintController.h"
#include "Pdf/MuPdfRuntime.h"
#include "Rendering/MuPdfWorkQueue.h"

#include <filesystem>
#include <shobjidl.h>
#include <wil/resource.h>

namespace
{
    bool PickPrintOutput(urpdf::PrintJobInput const& input, urpdf::GdiPrintSettings& job)
    {
        using urpdf::PrintOutput;
        COMDLG_FILTERSPEC filter{};
        switch (RequiredPrintOutput(job))
        {
        case PrintOutput::direct: return true;
        case PrintOutput::pdf: filter = { L"PDF document", L"*.pdf" }; break;
        case PrintOutput::xps: filter = { L"XPS document", L"*.xps" }; break;
        case PrintOutput::openXps: filter = { L"OpenXPS document", L"*.oxps" }; break;
        case PrintOutput::file: filter = { L"Printer output", L"*.prn" }; break;
        }

        auto dialog = winrt::create_instance<IFileSaveDialog>(CLSID_FileSaveDialog);
        FILEOPENDIALOGOPTIONS options{};
        winrt::check_hresult(dialog->GetOptions(&options));
        winrt::check_hresult(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST));
        winrt::check_hresult(dialog->SetTitle(L"Save Print Output As"));
        winrt::check_hresult(dialog->SetFileTypes(1, &filter));
        winrt::check_hresult(dialog->SetDefaultExtension(filter.pszSpec + 2));
        const auto name = std::filesystem::path(input.documentTitle).stem().wstring() + L"-printed";
        winrt::check_hresult(dialog->SetFileName(name.c_str()));
        const auto result = dialog->Show(input.hwnd);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) { return false; }
        winrt::check_hresult(result);

        winrt::com_ptr<IShellItem> item;
        winrt::check_hresult(dialog->GetResult(item.put()));
        wil::unique_cotaskmem_string path;
        winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH, path.put()));
        job.output = path.get();
        return true;
    }
}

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
        // Both modal dialogs pump window messages. Recheck shutdown before registering any work.
        auto stopped = [&] { return cancelled->load() || windowCancelled->load(); };
        if (!settings || stopped() || !PickPrintOutput(input, *settings) || stopped()) { return false; }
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
