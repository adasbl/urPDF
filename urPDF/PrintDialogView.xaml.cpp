#include "pch.h"
#include "PrintDialogView.xaml.h"
#if __has_include("PrintDialogView.g.cpp")
#include "PrintDialogView.g.cpp"
#endif
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <cmath>

namespace xaml = winrt::Microsoft::UI::Xaml;
using xaml::Visibility;

namespace winrt::urPDF::implementation
{
    static void ShowMessage(xaml::Controls::TextBlock const& label, hstring const& message)
    {
        label.Text(message);
        label.Visibility(message.empty() ? Visibility::Collapsed : Visibility::Visible);
    }

    // Keep driver calls separate from tracked PDF work. Only the dispatcher accesses the view.
    template<typename Work, typename Done>
    static fire_and_forget DriverTask(Microsoft::UI::Dispatching::DispatcherQueue dispatcher,
        Work work, Done done)
    {
        std::optional<std::invoke_result_t<Work&>> result;
        try
        {
            co_await resume_background();
            result.emplace(work());
        }
        catch (...) {}
        try
        {
            auto shared = std::make_shared<decltype(result)>(std::move(result));
            dispatcher.TryEnqueue([shared, done] { done(std::move(*shared)); });
        }
        catch (...) {}
    }

    PrintDialogView::PrintDialogView()
    {
        InitializeComponent();
        CopyOptions().SizeChanged([this](auto&&, auto&&)
        {
            // Reserve enough room for both controls at the current text scale.
            const bool stack = CopyOptions().ActualWidth() < 156 + Collate().DesiredSize().Width;
            xaml::Controls::Grid::SetColumn(Collate(), stack ? 0 : 1);
            xaml::Controls::Grid::SetRow(Collate(), stack ? 1 : 0);
        });
        m_timer.Interval(std::chrono::milliseconds(170));
        m_timer.Tick([weak = get_weak()](auto&&, auto&&)
        {
            if (auto self = weak.get())
            {
                self->m_timer.Stop();
                if (self->m_editing) { self->Resolve(); }
                else { self->Refresh(); }
            }
        });
        auto selection = [this](auto&&, auto&&) { if (!m_updating && m_preview) { Resolve(); } };
        Pages().SelectionChanged(selection);
        Subset().SelectionChanged(selection);
        Scaling().SelectionChanged([this](auto&&, auto&&) { if (!m_updating) { Refresh(); } });
        RangeText().TextChanged([this](auto&&, auto&&)
        {
            if (Pages().SelectedIndex() == 2 && !m_updating) { Delay(true); }
        });
        Viewport().SizeChanged([this](auto&&, auto&&) { Delay(false); });
        Previous().Click([this](auto&&, auto&&) { if (m_state.index) { --m_state.index; Refresh(); } });
        Next().Click([this](auto&&, auto&&)
        {
            if (m_state.index + 1 < m_state.pages.size()) { ++m_state.index; Refresh(); }
        });
        Printer().SelectionChanged([this](auto&&, auto&&)
        {
            if (!m_updating && Printer().SelectedIndex() >= 0)
            {
                urpdf::PrinterConfiguration config;
                config.name = unbox_value<hstring>(Printer().SelectedItem());
                Configure(std::move(config));
            }
        });
        auto changed = [this](auto&&, auto&&)
        {
            if (m_updating || !m_ready || m_busy || !m_preview) { return; }
            Submit().IsEnabled(false);
            // Let the combo box finish its selection before disabling driver controls.
            if (!DispatcherQueue().TryEnqueue([weak = get_weak(), version = m_version]
                {
                    if (auto self = weak.get(); self && self->m_version == version) { self->OptionsChanged(); }
                }))
            {
                OptionsChanged();
            }
        };
        PaperSize().SelectionChanged(changed);
        Duplex().SelectionChanged(changed);
        OrientationMode().SelectionChanged(changed);
        ColorMode().SelectionChanged(changed);
        Collate().Click(changed);
        Copies().ValueChanged(changed);
        PropertiesButton().Click([this](auto&&, auto&&)
        {
            auto config = m_config;
            auto version = m_version;
            try
            {
                if (urpdf::PrinterProperties(m_input.hwnd, config) && version == m_version)
                {
                    Configure(std::move(config));
                }
            }
            catch (...) { ShowMessage(DeviceMessage(), L"Could not open printer properties."); }
        });
        Submit().Click([this](auto&&, auto&&) { Prepare(); });
        Dismiss().Click([this](auto&&, auto&&) { auto cancel = m_cancel; if (cancel) { cancel(); } });
        SystemButton().Click([this](auto&&, auto&&)
        {
            auto submit = m_submit;
            if (submit) { submit(std::nullopt); }
        });
        KeyDown([this](auto&&, xaml::Input::KeyRoutedEventArgs const& args)
        {
            if (args.Key() == Windows::System::VirtualKey::Escape && !args.Handled() && m_cancel)
            {
                args.Handled(true);
                auto cancel = m_cancel;
                cancel();
            }
        });
    }

    void PrintDialogView::Open(urpdf::PrintJobInput const& input, std::shared_ptr<urpdf::MuPdfRuntime> runtime,
        SubmitJob submit, std::function<void()> cancel)
    {
        m_input = input;
        m_submit = std::move(submit);
        m_cancel = std::move(cancel);
        m_updating = true;
        m_busy = m_ready = m_editing = false;
        m_state = {};
        m_config = {};
        DocumentTitle().Text(input.documentTitle);
        xaml::Controls::ToolTipService::SetToolTip(DocumentTitle(), box_value(hstring(input.documentTitle)));
        Printer().Items().Clear();
        Printer().IsEnabled(true);
        SystemButton().IsEnabled(true);
        Pages().SelectedIndex(0);
        Subset().SelectedIndex(0);
        Scaling().SelectedIndex(0);
        RangeText().Text(L"");
        ShowMessage(DeviceMessage(), L"Finding printers...");
        m_updating = false;
        m_preview = std::make_shared<PrintPreviewController>(std::move(runtime), input.documentPath,
            input.pageCount, DispatcherQueue(), [weak = get_weak()](PreviewImage* image)
            {
                if (auto self = weak.get()) { self->Show(image); }
            });
        Resolve();
        Printer().Focus(xaml::FocusState::Programmatic);
        DriverTask(DispatcherQueue(), urpdf::EnumeratePrinters,
            [weak = get_weak(), version = ++m_version](std::optional<urpdf::PrinterList> list)
            {
                auto self = weak.get();
                if (!self || version != self->m_version) { return; }
                if (!list || list->names.empty()) { self->Failure(L"No printers available."); return; }
                int index = 0;
                for (auto& name : list->names)
                {
                    if (name == list->preferred) { index = int(self->Printer().Items().Size()); }
                    self->Printer().Items().Append(box_value(hstring(name)));
                }
                self->Printer().SelectedIndex(index);
            });
    }

    void PrintDialogView::Close()
    {
        ++m_version;
        m_timer.Stop();
        if (m_preview) { m_preview->Close(); }
        m_preview.reset();
        m_submit = {};
        m_cancel = {};
        ClearImage();
    }

    void PrintDialogView::UpdateButtons()
    {
        Submit().IsEnabled(m_state.CanPrint(m_ready, m_busy) && !m_editing);
        const bool enabled = m_ready && !m_busy;
        PaperSize().IsEnabled(enabled);
        OrientationMode().IsEnabled(enabled && (m_config.data().dmFields & DM_ORIENTATION));
        ColorMode().IsEnabled(enabled && m_config.color);
        Duplex().IsEnabled(enabled && m_config.duplex);
        Copies().IsEnabled(enabled && m_config.copies > 1);
        Collate().IsEnabled(enabled && m_config.collate && Copies().Value() > 1);
        PropertiesButton().IsEnabled(m_ready && !m_busy);
        Printer().IsEnabled(!m_busy);
        SystemButton().IsEnabled(!m_busy);
        Pages().IsEnabled(!m_busy);
        Scaling().IsEnabled(!m_busy);
        Subset().IsEnabled(!m_busy);
        RangeText().IsEnabled(!m_busy);
    }

    void PrintDialogView::Failure(hstring const& message)
    {
        m_busy = false;
        ShowMessage(DeviceMessage(), message);
        Loading().IsActive(false);
        UpdateButtons();
    }

    void PrintDialogView::Configure(urpdf::PrinterConfiguration config)
    {
        m_ready = false;
        UpdateButtons();
        ShowMessage(DeviceMessage(), config.name == m_config.name ? L"" : L"Checking printer settings...");
        if (config.name != m_config.name || config.paperMode != m_config.paperMode || config.automatic != m_config.automatic ||
            config.gray != m_config.gray || config.data().dmPaperSize != m_config.data().dmPaperSize ||
            config.data().dmOrientation != m_config.data().dmOrientation || config.data().dmDuplex != m_config.data().dmDuplex)
        {
            m_preview->Clear();
            ClearImage();
        }
        DriverTask(DispatcherQueue(), [config = std::move(config)]() mutable
            { return urpdf::ConfigurePrinter(std::move(config)); },
            [weak = get_weak(), version = ++m_version](std::optional<urpdf::PrinterConfiguration> result)
            {
                auto self = weak.get();
                if (!self || version != self->m_version) { return; }
                if (!result)
                {
                    self->m_preview->Clear();
                    self->ClearImage();
                    self->Failure(L"Printer unavailable or settings rejected. Try another printer or the system dialog.");
                    return;
                }
                self->Apply(std::move(*result));
            });
    }

    void PrintDialogView::Apply(urpdf::PrinterConfiguration config)
    {
        m_updating = true;
        m_config = std::move(config);
        auto& c = m_config;
        auto& m = c.data();
        PaperSize().Items().Clear();
        PaperSize().Items().Append(box_value(hstring(L"Printer default (" + c.defaultPaperName + L")")));
        PaperSize().Items().Append(box_value(hstring(L"Auto (match PDF page size)")));
        int index = c.paperMode == urpdf::PaperMode::matchPage ? 1 : 0;
        for (auto const& p : c.papers)
        {
            if (c.paperMode == urpdf::PaperMode::manual && p.id == m.dmPaperSize)
            {
                index = int(PaperSize().Items().Size());
            }
            PaperSize().Items().Append(box_value(hstring(p.name)));
        }
        PaperSize().SelectedIndex(index);
        OrientationMode().SelectedIndex(c.automatic ? 0 : (m.dmOrientation == DMORIENT_LANDSCAPE ? 2 : 1));
        Duplex().SelectedIndex(c.duplex ? std::clamp(int(m.dmDuplex) - 1, 0, 2) : 0);
        Copies().Maximum(c.copies);
        Copies().Value(std::clamp(int(m.dmCopies), 1, c.copies));
        Collate().IsChecked(c.collate && m.dmCollate == DMCOLLATE_TRUE);
        ColorMode().SelectedIndex(c.gray ? 1 : 0);
        ShowMessage(DeviceMessage(), c.adjusted ? L"The printer adjusted your settings. Review them before printing." : L"");
        m_updating = false;
        m_ready = true;
        Refresh();
    }

    void PrintDialogView::OptionsChanged()
    {
        if (m_updating || !m_ready || m_busy || !m_preview) { return; }
        auto c = m_config;
        auto& m = c.data();
        const int selected = PaperSize().SelectedIndex();
        if (selected < 0) { return; }
        if (selected < 2)
        {
            const auto mode = selected == 0 ? urpdf::PaperMode::printerDefault : urpdf::PaperMode::matchPage;
            if (mode != c.paperMode) { urpdf::SelectPaper(c, mode); }
        }
        else
        {
            const size_t paperIndex = size_t(selected - 2);
            if (paperIndex >= c.papers.size()) { return; }
            const auto id = c.papers[paperIndex].id;
            if (m.dmPaperSize != id || c.paperMode != urpdf::PaperMode::manual)
            {
                urpdf::SelectPaper(c, urpdf::PaperMode::manual, id);
            }
        }
        c.automatic = OrientationMode().SelectedIndex() == 0;
        if (!c.automatic) { m.dmOrientation = short(OrientationMode().SelectedIndex()); }
        if (c.duplex) { m.dmDuplex = short(Duplex().SelectedIndex() + 1); }
        if (c.copies > 1)
        {
            auto value = Copies().Value();
            m.dmCopies = std::isfinite(value) ? short(std::clamp(std::round(value), 1., double(c.copies))) : 1;
        }
        if (c.collate) { m.dmCollate = Collate().IsChecked().Value() ? DMCOLLATE_TRUE : DMCOLLATE_FALSE; }
        c.gray = ColorMode().SelectedIndex() == 1;
        if (m.dmFields & DM_COLOR) { m.dmColor = c.gray ? DMCOLOR_MONOCHROME : DMCOLOR_COLOR; }
        Configure(std::move(c));
    }

    void PrintDialogView::Delay(bool range)
    {
        if (!m_preview || m_updating) { return; }
        if (range)
        {
            m_editing = true;
            ShowMessage(RangeMessage(), L"");
            Refresh();
        }
        m_timer.Stop();
        m_timer.Start();
    }

    void PrintDialogView::Resolve()
    {
        m_editing = false;
        RangeText().Visibility(Pages().SelectedIndex() == 2 ? Visibility::Visible : Visibility::Collapsed);
        m_state.Resolve(urpdf::PrintSelection(Pages().SelectedIndex()), m_input.pageCount,
            m_input.currentPage, RangeText().Text(), urpdf::PrintSubset(Subset().SelectedIndex()));
        ShowMessage(RangeMessage(), hstring(m_state.error));
        Refresh();
    }

    void PrintDialogView::Refresh()
    {
        if (!m_preview) { return; }
        UpdateButtons();
        const auto count = m_state.pages.size();
        Summary().Text(std::to_wstring(count) + (count == 1 ? L" page" : L" pages"));
        Previous().IsEnabled(!m_editing && m_state.index > 0);
        Next().IsEnabled(!m_editing && m_state.index + 1 < count);
        if (!count || m_editing)
        {
            Counter().Text(L"");
            m_preview->Clear();
            ClearImage();
            if (!m_editing) { ShowMessage(PreviewError(), hstring(m_state.error)); }
            return;
        }
        int page = m_state.pages[m_state.index];
        auto text = L"Page " + std::to_wstring(m_state.index + 1) + L" of " + std::to_wstring(count);
        if (count != size_t(m_input.pageCount) || page != int(m_state.index + 1))
        {
            text += L" (PDF " + std::to_wstring(page) + L")";
        }
        Counter().Text(text);
        if (!m_ready || !Viewport().XamlRoot()) { return; }
        const double dpi = Viewport().XamlRoot().RasterizationScale();
        const int width = int(Viewport().ActualWidth() * dpi);
        const int height = int(Viewport().ActualHeight() * dpi);
        if (width <= 0 || height <= 0) { return; }
        PreviewRequest request{page, urpdf::PrintScale(Scaling().SelectedIndex()), m_config.gray,
            width, height, m_config.metrics, m_config.estimated, m_config.autoPaper};
        if (!m_preview->Matches(request))
        {
            // Preserve the note height during rendering without showing the previous page's paper.
            if (m_config.autoPaper && Estimate().Visibility() == Visibility::Visible)
            {
                Estimate().Text(L"Matching paper...");
            }
            Preview().Source(nullptr);
            Sheet().Visibility(Visibility::Collapsed);
            ShowMessage(PreviewError(), L"");
            Loading().IsActive(true);
            m_preview->Request(request);
        }
    }

    void PrintDialogView::ClearImage()
    {
        Preview().Source(nullptr);
        Sheet().Visibility(Visibility::Collapsed);
        ShowMessage(Estimate(), L"");
        ShowMessage(PreviewError(), L"");
        Loading().IsActive(false);
    }

    void PrintDialogView::Show(PreviewImage* image)
    {
        ClearImage();
        if (image)
        {
            try
            {
                auto& l = image->layout;
                xaml::Media::Imaging::WriteableBitmap bitmap(l.raster.rasterWidth, l.raster.rasterHeight);
                auto buffer = bitmap.PixelBuffer();
                if (buffer.Capacity() < image->pixels.size()) { throw hresult_invalid_argument(); }
                std::memcpy(buffer.data(), image->pixels.data(), image->pixels.size());
                bitmap.Invalidate();
                Surface().Width(l.width);
                Surface().Height(l.height);
                xaml::Controls::Canvas::SetLeft(Preview(), l.x);
                xaml::Controls::Canvas::SetTop(Preview(), l.y);
                Preview().Width(l.imageWidth);
                Preview().Height(l.imageHeight);
                Preview().Source(bitmap);
                Sheet().Visibility(Visibility::Visible);
                std::wstring note;
                if (m_config.autoPaper)
                {
                    note = image->paperName.empty() ? L"Printer default (" + m_config.defaultPaperName + L")" : image->paperName;
                }
                if (image->estimated) { note += note.empty() ? L"Estimated margins" : L" - Estimated margins"; }
                ShowMessage(Estimate(), hstring(note));
                return;
            }
            catch (...) { m_preview->Clear(); }
        }
        ShowMessage(PreviewError(), L"Preview unavailable.");
    }

    void PrintDialogView::Prepare()
    {
        if (!m_state.CanPrint(m_ready, m_busy) || m_editing) { return; }
        m_busy = true;
        UpdateButtons();
        ShowMessage(DeviceMessage(), L"Preparing to print...");
        DriverTask(DispatcherQueue(), [config = m_config]() mutable { return urpdf::PreparePrinter(std::move(config)); },
            [weak = get_weak(), version = ++m_version](std::optional<urpdf::GdiPrintSettings> job)
            {
                auto self = weak.get();
                if (!self || version != self->m_version) { return; }
                if (!job) { self->Failure(L"Could not prepare printer. Check settings and try again."); return; }
                job->pages = self->m_state.pages;
                job->scale = urpdf::PrintScale(self->Scaling().SelectedIndex());
                auto submit = self->m_submit;
                submit(std::move(job));
            });
    }
}
