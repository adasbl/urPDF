#pragma once
#include "PrintDialogView.g.h"
#include "Printing/PrinterConfiguration.h"
#include "Printing/PrintPreviewController.h"

namespace winrt::urPDF::implementation
{
    struct PrintDialogView : PrintDialogViewT<PrintDialogView>
    {
        using SubmitJob = std::function<void(std::optional<urpdf::GdiPrintSettings>)>;
        PrintDialogView();
        void Open(urpdf::PrintJobInput const&, std::shared_ptr<urpdf::MuPdfRuntime>, SubmitJob, std::function<void()>);
        void Close();
    private:
        void Configure(urpdf::PrinterConfiguration);
        void Apply(urpdf::PrinterConfiguration);
        void OptionsChanged();
        void Resolve();
        void Refresh();
        void Show(PreviewImage*);
        void ClearImage();
        void Prepare();
        void Failure(hstring const&);
        void Delay(bool range);
        void UpdateButtons();
        urpdf::PrintJobInput m_input{};
        urpdf::PrintDialogState m_state;
        urpdf::PrinterConfiguration m_config;
        std::shared_ptr<PrintPreviewController> m_preview;
        SubmitJob m_submit;
        std::function<void()> m_cancel;
        Microsoft::UI::Xaml::DispatcherTimer m_timer;
        uint64_t m_version{};
        bool m_updating{}, m_ready{}, m_busy{}, m_editing{};
    };
}
namespace winrt::urPDF::factory_implementation
{
    struct PrintDialogView : PrintDialogViewT<PrintDialogView, implementation::PrintDialogView> {};
}
