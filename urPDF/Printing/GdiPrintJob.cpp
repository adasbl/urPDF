#include <winrt/base.h>

#include "Printing/GdiPrintJob.h"
#include "Printing/PrinterConfiguration.h"
#include "Printing/PrintRasterizer.h"
#include "resource.h"

#include <commdlg.h>
#include <wil/resource.h>

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <system_error>

namespace
{
    struct PrintOptionsPage
    {
        urpdf::PrintScale scale{ urpdf::PrintScale::fit };
        bool center{ true };
        bool autoOrientation{ true };
        bool matchPaper{ true };
    };

    // Windows 11's modern print dialog ignores PRINTDLGEX property pages, so the options get their own dialog.
    INT_PTR CALLBACK PrintOptionsProc(HWND dialog, UINT message, WPARAM wParam, LPARAM parameter) noexcept
    {
        if (message == WM_INITDIALOG)
        {
            SetWindowLongPtrW(dialog, DWLP_USER, parameter);
            auto const& options = *reinterpret_cast<PrintOptionsPage const*>(parameter);
            const auto combo = GetDlgItem(dialog, IDC_PRINT_SCALE);
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Fit to printable area"));
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Shrink oversized pages"));
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Actual size"));
            SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(options.scale), 0);
            CheckDlgButton(dialog, IDC_PRINT_CENTER, options.center ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(dialog, IDC_PRINT_AUTO_ORIENT, options.autoOrientation ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(dialog, IDC_PRINT_MATCH_PAPER, options.matchPaper ? BST_CHECKED : BST_UNCHECKED);
            return TRUE;
        }
        if (message != WM_COMMAND) { return FALSE; }
        if (LOWORD(wParam) == IDCANCEL)
        {
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }
        if (LOWORD(wParam) != IDOK) { return FALSE; }

        auto& options = *reinterpret_cast<PrintOptionsPage*>(GetWindowLongPtrW(dialog, DWLP_USER));
        const auto scale = SendDlgItemMessageW(dialog, IDC_PRINT_SCALE, CB_GETCURSEL, 0, 0);
        options.scale = scale == 1 ? urpdf::PrintScale::shrink
            : scale == 2 ? urpdf::PrintScale::actual : urpdf::PrintScale::fit;
        options.center = IsDlgButtonChecked(dialog, IDC_PRINT_CENTER) == BST_CHECKED;
        options.autoOrientation = IsDlgButtonChecked(dialog, IDC_PRINT_AUTO_ORIENT) == BST_CHECKED;
        options.matchPaper = IsDlgButtonChecked(dialog, IDC_PRINT_MATCH_PAPER) == BST_CHECKED;
        EndDialog(dialog, IDOK);
        return TRUE;
    }

    urpdf::PrintDeviceMetrics ReadPrinterMetrics(HDC dc)
    {
        return { GetDeviceCaps(dc, LOGPIXELSX), GetDeviceCaps(dc, LOGPIXELSY),
            GetDeviceCaps(dc, PHYSICALWIDTH), GetDeviceCaps(dc, PHYSICALHEIGHT),
            GetDeviceCaps(dc, PHYSICALOFFSETX), GetDeviceCaps(dc, PHYSICALOFFSETY),
            GetDeviceCaps(dc, HORZRES), GetDeviceCaps(dc, VERTRES) };
    }

    // GDI calls the abort procedure on the thread issuing the spooler calls.
    thread_local std::atomic<bool> const* PrintCancellation = nullptr;

    BOOL CALLBACK ContinuePrint(HDC, int) noexcept
    {
        return !PrintCancellation || !PrintCancellation->load(std::memory_order_acquire);
    }

    void CheckPrintResult(bool success, char const* operation, DWORD error)
    {
        if (success) { return; }
        if (error != ERROR_SUCCESS)
        {
            throw std::system_error(static_cast<int>(error), std::system_category(), operation);
        }
        throw std::runtime_error(operation);
    }

    void CheckPrintResult(bool success, char const* operation)
    {
        if (!success) { CheckPrintResult(false, operation, GetLastError()); }
    }

    std::vector<urpdf::PrintPaperSize> ReadPrinterPapers(urpdf::GdiPrintSettings const& settings, DEVMODEW const* mode)
    {
        const auto name = settings.printerName.c_str();
        const auto port = settings.printerPort.c_str();
        return urpdf::ReadPrinterPapersFromCapabilities([&](WORD capability, void* output)
        {
            return DeviceCapabilitiesW(name, port, capability, static_cast<LPWSTR>(output), mode);
        });
    }

    struct DefaultPaperSetup
    {
        DWORD fields{};
        short paperSize{};
    };

    constexpr DWORD PaperFieldsMask = DM_PAPERSIZE | DM_PAPERLENGTH | DM_PAPERWIDTH | DM_FORMNAME;

    DefaultPaperSetup ReadDefaultPaper(DEVMODEW const& mode) noexcept
    {
        return { mode.dmFields & PaperFieldsMask, mode.dmPaperSize };
    }

    void SetPageSetup(HDC dc, DEVMODEW& mode, std::optional<urpdf::PrintOrientation> orientation,
        bool matchPaper, std::optional<short> paper, DefaultPaperSetup const& defaultPaper, urpdf::GdiSpoolApi const& api)
    {
        bool changed = false;
        if (orientation)
        {
            const short nativeOrientation = *orientation == urpdf::PrintOrientation::landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
            if (!(mode.dmFields & DM_ORIENTATION) || mode.dmOrientation != nativeOrientation)
            {
                mode.dmFields |= DM_ORIENTATION;
                mode.dmOrientation = nativeOrientation;
                changed = true;
            }
        }
        if (matchPaper)
        {
            // Explicit dimensions and form names take precedence over dmPaperSize in many drivers.
            const DWORD targetFields = paper ? DM_PAPERSIZE : defaultPaper.fields;
            const short targetPaper = paper ? *paper : defaultPaper.paperSize;
            if ((mode.dmFields & PaperFieldsMask) != targetFields
                || ((targetFields & DM_PAPERSIZE) && mode.dmPaperSize != targetPaper))
            {
                mode.dmFields = (mode.dmFields & ~PaperFieldsMask) | targetFields;
                mode.dmPaperSize = targetPaper;
                changed = true;
            }
        }
        if (!changed) { return; }
        SetLastError(ERROR_SUCCESS);
        CheckPrintResult(ResetDCW(dc, &mode) != nullptr, "Couldn't set the page size and orientation");
        SetLastError(ERROR_SUCCESS);
        CheckPrintResult(api.setAbortProc(dc, ContinuePrint) > 0, "Couldn't configure print cancellation");
    }

    void WriteBand(HDC dc, urpdf::PrintPageLayout const& layout, urpdf::PrintBand band, fz_pixmap const& pixmap)
    {
        BITMAPINFO bitmap{};
        bitmap.bmiHeader.biSize = sizeof(bitmap.bmiHeader);
        bitmap.bmiHeader.biWidth = layout.rasterWidth;
        bitmap.bmiHeader.biHeight = -band.height;
        bitmap.bmiHeader.biPlanes = 1;
        bitmap.bmiHeader.biBitCount = 32;
        bitmap.bmiHeader.biCompression = BI_RGB;
        const int startY = urpdf::PrintBandDestinationY(layout, band.top);
        const int endY = urpdf::PrintBandDestinationY(layout, band.top + band.height);
        SetLastError(ERROR_SUCCESS);
        const int written = StretchDIBits(dc, layout.destinationX, startY, layout.destinationWidth, endY - startY,
            0, 0, layout.rasterWidth, band.height, pixmap.samples, &bitmap, DIB_RGB_COLORS, SRCCOPY);
        CheckPrintResult(written != 0 && static_cast<DWORD>(written) != GDI_ERROR, "Couldn't send a band to the printer");
    }
}

namespace urpdf
{
    std::vector<PrintPaperSize> ReadPrinterPapersFromCapabilities(DeviceCapabilitiesFn const& query)
    {
        if (!query) { return {}; }
        const int count = query(DC_PAPERS, nullptr);
        if (count <= 0 || query(DC_PAPERSIZE, nullptr) != count) { return {}; }

        std::vector<WORD> ids(static_cast<std::size_t>(count));
        std::vector<POINT> sizes(static_cast<std::size_t>(count));
        if (query(DC_PAPERS, ids.data()) != count || query(DC_PAPERSIZE, sizes.data()) != count)
        {
            return {};
        }

        std::vector<PrintPaperSize> papers;
        papers.reserve(ids.size());
        for (std::size_t i = 0; i < ids.size(); ++i)
        {
            // Custom paper needs explicit dimensions, which drivers such as Microsoft Print to PDF reject.
            if (ids[i] >= DMPAPER_USER) { continue; }
            papers.push_back({ static_cast<short>(ids[i]), sizes[i].x, sizes[i].y });
        }
        return papers;
    }

    std::optional<GdiPrintSettings> ShowGdiPrintDialog(PrintJobInput const& input)
    {
        PrintOptionsPage options;
        SetLastError(ERROR_SUCCESS);
        const INT_PTR optionsResult = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_PRINT_OPTIONS),
            input.hwnd, PrintOptionsProc, reinterpret_cast<LPARAM>(&options));
        CheckPrintResult(optionsResult > 0, "Couldn't show the print options");
        if (optionsResult != IDOK) { return std::nullopt; }

        std::array<PRINTPAGERANGE, 64> nativeRanges{};
        PRINTDLGEXW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = input.hwnd;
        dialog.Flags = PD_RETURNDC | PD_USEDEVMODECOPIESANDCOLLATE | PD_NOSELECTION | PD_NOWARNING;
        dialog.nMinPage = 1;
        dialog.nMaxPage = static_cast<DWORD>(input.pageCount);
        dialog.nMaxPageRanges = static_cast<DWORD>(nativeRanges.size());
        dialog.lpPageRanges = nativeRanges.data();
        dialog.nCopies = 1;
        dialog.nStartPage = START_PAGE_GENERAL;
        const HRESULT result = PrintDlgExW(&dialog);
        std::unique_ptr<std::remove_pointer_t<HGLOBAL>, GlobalMemoryDeleter> deviceNames(dialog.hDevNames);
        GdiPrintSettings settings;
        settings.dc.reset(dialog.hDC);
        settings.deviceMode.reset(dialog.hDevMode);
        winrt::check_hresult(result);
        if (dialog.dwResultAction != PD_RESULT_PRINT) { return std::nullopt; }
        if (!settings.dc) { throw std::runtime_error("Windows did not return a printer device."); }

        settings.scale = options.scale;
        settings.center = options.center;
        settings.autoOrientation = options.autoOrientation;
        settings.matchPaper = options.matchPaper;
        if (deviceNames)
        {
            if (const auto names = static_cast<DEVNAMES const*>(GlobalLock(deviceNames.get())))
            {
                const auto base = reinterpret_cast<wchar_t const*>(names);
                settings.printerName = base + names->wDeviceOffset;
                settings.printerPort = base + names->wOutputOffset;
                GlobalUnlock(deviceNames.get());
            }
        }
        settings.printToFile = (dialog.Flags & PD_PRINTTOFILE) != 0;
        if (settings.printerPort.empty() || RequiredPrintOutput(settings) != PrintOutput::direct)
        {
            ReadPrintDestination(settings);
        }
        if (dialog.Flags & PD_PAGENUMS)
        {
            for (DWORD i = 0; i < dialog.nPageRanges; ++i)
            {
                settings.ranges.push_back({ static_cast<int>(nativeRanges[i].nFromPage), static_cast<int>(nativeRanges[i].nToPage) });
            }
        }
        else if (dialog.Flags & PD_CURRENTPAGE)
        {
            settings.ranges.push_back({ input.currentPage, input.currentPage });
        }
        else
        {
            settings.ranges.push_back({ 1, input.pageCount });
        }
        return settings;
    }

    void SpoolGdiPrintJob(MuPdfRuntime& runtime, PrintJobInput const& input, GdiPrintSettings const& settings,
        std::atomic<bool> const& cancelled, PrintProgress const& progress, GdiSpoolApi const& api)
    {
        if (cancelled.load(std::memory_order_acquire)) { return; }
        PrintRasterDocument document(runtime, input.documentPath);
        const int pageCount = document.PageCount();
        if (input.pageCount != pageCount)
        {
            throw std::runtime_error("The PDF page count changed. Reopen the document before printing it.");
        }
        const auto systemPages = settings.pages.empty() ? SelectPrintPages(settings.ranges, pageCount) : std::vector<int>{};
        const auto& pages = settings.pages.empty() ? systemPages : settings.pages;
        DEVMODEW const* activeMode = nullptr;

        PrintCancellation = &cancelled;
        const auto clearCancellation = wil::scope_exit([] { PrintCancellation = nullptr; });
        const HDC dc = settings.dc.get();
        SetLastError(ERROR_SUCCESS);
        CheckPrintResult(api.setAbortProc(dc, ContinuePrint) > 0, "Couldn't configure print cancellation");

        DEVMODEW* mode = nullptr;
        if (settings.autoOrientation || settings.matchPaper)
        {
            SetLastError(ERROR_SUCCESS);
            mode = static_cast<DEVMODEW*>(GlobalLock(settings.deviceMode.get()));
            CheckPrintResult(mode != nullptr, "Couldn't read the printer settings for the page setup");
        }
        const auto unlockMode = wil::scope_exit([&] { if (mode) { GlobalUnlock(settings.deviceMode.get()); } });
        const auto defaultPaper = mode ? ReadDefaultPaper(*mode) : DefaultPaperSetup{};
        const auto papers = settings.matchPaper && !settings.printerName.empty()
            ? ReadPrinterPapers(settings, mode) : std::vector<PrintPaperSize>{};

        bool started = false;
        auto abortJob = wil::scope_exit([&] { if (started) { api.abortDoc(dc); } });
        for (std::size_t i = 0; i < pages.size(); ++i)
        {
            if (cancelled.load(std::memory_order_acquire)) { return; }
            progress(static_cast<int>(i + 1), static_cast<int>(pages.size()));
            const auto page = document.LoadPage(pages[i]);
            if (cancelled.load(std::memory_order_acquire)) { return; }
            if (mode)
            {
                const auto bounds = page.Bounds();
                SetPageSetup(dc, *mode,
                    settings.autoOrientation ? std::optional{ NativePrintOrientation(bounds) } : std::nullopt,
                    settings.matchPaper, MatchPrintPaper(bounds, papers), defaultPaper, api);
            }
            if (!settings.variants[0].empty())
            {
                const int next = NativePrintOrientation(page.Bounds()) == PrintOrientation::landscape ? 1 : 0;
                auto paper = settings.autoPaper ? settings.autoPaper->Resolve(page.Bounds()) : nullptr;
                auto const& variants = paper ? paper->variants : settings.variants;
                auto variant = reinterpret_cast<const DEVMODEW*>(variants[next].data());
                // Both the default variants and cached variants live for the whole job.
                if (activeMode != variant)
                {
                    CheckPrintResult(ResetDCW(dc, variant) != nullptr, "Could not set paper and orientation");
                    CheckPrintResult(api.setAbortProc(dc, ContinuePrint) > 0, "Could not restore cancellation");
                    activeMode = variant;
                }
            }
            const auto layout = CalculatePrintPageLayout(page.Bounds(), api.metrics ? api.metrics(dc) : ReadPrinterMetrics(dc), settings.scale, settings.center);
            const int bandRows = PrintBandRowLimit(layout.rasterWidth);
            if (!started)
            {
                DOCINFOW info{};
                info.cbSize = sizeof(info);
                info.lpszDocName = input.documentTitle.c_str();
                if (!settings.output.empty()) { info.lpszOutput = settings.output.c_str(); }
                SetLastError(ERROR_SUCCESS);
                const int jobId = api.startDoc(dc, &info);
                const DWORD error = GetLastError();
                if (PrintStartCancelled(jobId, error)) { return; }
                CheckPrintResult(jobId > 0, "Couldn't start the print job", error);
                started = true;
            }

            SetLastError(ERROR_SUCCESS);
            CheckPrintResult(api.startPage(dc) > 0, "Couldn't start a printed page");
            for (int top = 0; top < layout.rasterHeight;)
            {
                if (cancelled.load(std::memory_order_acquire)) { return; }
                const PrintBand band{ top, (std::min)(bandRows, layout.rasterHeight - top) };
                const auto pixmap = page.RenderBand(layout, band, settings.grayscale);
                if (cancelled.load(std::memory_order_acquire)) { return; }
                WriteBand(dc, layout, band, *pixmap);
                top += band.height;
            }
            SetLastError(ERROR_SUCCESS);
            CheckPrintResult(api.endPage(dc) > 0, "Couldn't finish a printed page");
        }
        if (cancelled.load(std::memory_order_acquire)) { return; }
        SetLastError(ERROR_SUCCESS);
        CheckPrintResult(api.endDoc(dc) > 0, "Couldn't finish the print job");
        abortJob.release();
    }
}
