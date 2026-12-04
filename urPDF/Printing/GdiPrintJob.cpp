#include "pch.h"

#include "Printing/GdiPrintJob.h"
#include "Printing/PrintRasterizer.h"
#include "resource.h"

#include <commctrl.h>
#include <commdlg.h>
#include <wil/resource.h>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace
{
    constexpr int CustomRangeLimit = 4096;

    struct PrintOptionsPage
    {
        int pageCount;
        std::vector<urpdf::PrintPageRange> ranges;
        urpdf::PrintScale scale{ urpdf::PrintScale::fit };
        bool center{ true };
        bool autoOrientation{ true };
    };

    INT_PTR CALLBACK PrintOptionsProc(HWND dialog, UINT message, WPARAM, LPARAM parameter) noexcept
    {
        if (message == WM_INITDIALOG)
        {
            const auto page = reinterpret_cast<PROPSHEETPAGEW const*>(parameter);
            SetWindowLongPtrW(dialog, DWLP_USER, page->lParam);
            const auto combo = GetDlgItem(dialog, IDC_PRINT_SCALE);
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Fit to printable area"));
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Shrink oversized pages"));
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Actual size"));
            SendMessageW(combo, CB_SETCURSEL, 0, 0);
            SendDlgItemMessageW(dialog, IDC_PRINT_RANGE, EM_SETLIMITTEXT, CustomRangeLimit, 0);
            CheckDlgButton(dialog, IDC_PRINT_CENTER, BST_CHECKED);
            CheckDlgButton(dialog, IDC_PRINT_AUTO_ORIENT, BST_CHECKED);
            return TRUE;
        }
        if (message != WM_NOTIFY || reinterpret_cast<NMHDR const*>(parameter)->code != PSN_APPLY)
        {
            return FALSE;
        }

        auto& options = *reinterpret_cast<PrintOptionsPage*>(GetWindowLongPtrW(dialog, DWLP_USER));
        try
        {
            std::array<wchar_t, CustomRangeLimit + 1> buffer{};
            const auto length = GetDlgItemTextW(dialog, IDC_PRINT_RANGE, buffer.data(), static_cast<int>(buffer.size()));
            const std::wstring_view text(buffer.data(), length);
            if (text.find_first_not_of(L" \t\r\n") == text.npos)
            {
                options.ranges.clear();
            }
            else
            {
                auto ranges = urpdf::ParsePrintPageRanges(text, options.pageCount);
                if (!ranges)
                {
                    SetDlgItemTextW(dialog, IDC_PRINT_RANGE_ERROR, L"Enter valid page numbers and ranges, for example 1-3, 5.");
                    SetWindowLongPtrW(dialog, DWLP_MSGRESULT, PSNRET_INVALID);
                    return TRUE;
                }
                options.ranges = std::move(*ranges);
            }
            const auto scale = SendDlgItemMessageW(dialog, IDC_PRINT_SCALE, CB_GETCURSEL, 0, 0);
            options.scale = scale == 1 ? urpdf::PrintScale::shrink
                : scale == 2 ? urpdf::PrintScale::actual : urpdf::PrintScale::fit;
            options.center = IsDlgButtonChecked(dialog, IDC_PRINT_CENTER) == BST_CHECKED;
            options.autoOrientation = IsDlgButtonChecked(dialog, IDC_PRINT_AUTO_ORIENT) == BST_CHECKED;
            SetDlgItemTextW(dialog, IDC_PRINT_RANGE_ERROR, L"");
            SetWindowLongPtrW(dialog, DWLP_MSGRESULT, PSNRET_NOERROR);
        }
        catch (...)
        {
            SetDlgItemTextW(dialog, IDC_PRINT_RANGE_ERROR, L"Couldn't read the print options.");
            SetWindowLongPtrW(dialog, DWLP_MSGRESULT, PSNRET_INVALID);
        }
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

    void CheckPrintResult(bool success, char const* operation)
    {
        if (success) { return; }
        const DWORD error = GetLastError();
        if (error != ERROR_SUCCESS)
        {
            throw std::system_error(static_cast<int>(error), std::system_category(), operation);
        }
        throw std::runtime_error(operation);
    }

    void SetPrintOrientation(HDC dc, DEVMODEW& mode, urpdf::PrintOrientation orientation)
    {
        const short nativeOrientation = orientation == urpdf::PrintOrientation::landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
        if ((mode.dmFields & DM_ORIENTATION) && mode.dmOrientation == nativeOrientation) { return; }
        mode.dmFields |= DM_ORIENTATION;
        mode.dmOrientation = nativeOrientation;
        SetLastError(ERROR_SUCCESS);
        CheckPrintResult(ResetDCW(dc, &mode) != nullptr, "Couldn't set the page orientation");
        SetLastError(ERROR_SUCCESS);
        CheckPrintResult(SetAbortProc(dc, ContinuePrint) > 0, "Couldn't configure print cancellation");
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
    std::optional<GdiPrintSettings> ShowGdiPrintDialog(PrintJobInput const& input)
    {
        PrintOptionsPage options{ input.pageCount };
        PROPSHEETPAGEW page{};
        page.dwSize = sizeof(page);
        page.hInstance = GetModuleHandleW(nullptr);
        page.pszTemplate = MAKEINTRESOURCEW(IDD_PRINT_OPTIONS);
        page.pfnDlgProc = PrintOptionsProc;
        page.lParam = reinterpret_cast<LPARAM>(&options);
        SetLastError(ERROR_SUCCESS);
        auto propertyPage = CreatePropertySheetPageW(&page);
        CheckPrintResult(propertyPage != nullptr, "Couldn't create the print options page");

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
        dialog.nPropertyPages = 1;
        dialog.lphPropertyPages = &propertyPage;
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
        if (dialog.Flags & PD_PRINTTOFILE) { settings.output = L"FILE:"; }
        if (!options.ranges.empty())
        {
            settings.ranges = std::move(options.ranges);
        }
        else if (dialog.Flags & PD_PAGENUMS)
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
        std::atomic<bool> const& cancelled, PrintProgress const& progress)
    {
        if (cancelled.load(std::memory_order_acquire)) { return; }
        PrintRasterDocument document(runtime, input.documentPath);
        const int pageCount = document.PageCount();
        if (input.pageCount != pageCount)
        {
            throw std::runtime_error("The PDF page count changed. Reopen the document before printing it.");
        }
        const auto pages = SelectPrintPages(settings.ranges, pageCount);

        PrintCancellation = &cancelled;
        const auto clearCancellation = wil::scope_exit([] { PrintCancellation = nullptr; });
        const HDC dc = settings.dc.get();
        SetLastError(ERROR_SUCCESS);
        CheckPrintResult(SetAbortProc(dc, ContinuePrint) > 0, "Couldn't configure print cancellation");

        DEVMODEW* mode = nullptr;
        if (settings.autoOrientation)
        {
            SetLastError(ERROR_SUCCESS);
            mode = static_cast<DEVMODEW*>(GlobalLock(settings.deviceMode.get()));
            CheckPrintResult(mode != nullptr, "Couldn't read the printer settings for automatic orientation");
        }
        const auto unlockMode = wil::scope_exit([&] { if (mode) { GlobalUnlock(settings.deviceMode.get()); } });

        bool started = false;
        auto abortJob = wil::scope_exit([&] { if (started) { AbortDoc(dc); } });
        for (std::size_t i = 0; i < pages.size(); ++i)
        {
            if (cancelled.load(std::memory_order_acquire)) { return; }
            progress(static_cast<int>(i + 1), static_cast<int>(pages.size()));
            const auto page = document.LoadPage(pages[i]);
            if (cancelled.load(std::memory_order_acquire)) { return; }
            if (mode) { SetPrintOrientation(dc, *mode, NativePrintOrientation(page.Bounds())); }
            const auto layout = CalculatePrintPageLayout(page.Bounds(), ReadPrinterMetrics(dc), settings.scale, settings.center);
            const int bandRows = PrintBandRowLimit(layout.rasterWidth);
            if (!started)
            {
                DOCINFOW info{};
                info.cbSize = sizeof(info);
                info.lpszDocName = input.documentTitle.c_str();
                if (!settings.output.empty()) { info.lpszOutput = settings.output.c_str(); }
                SetLastError(ERROR_SUCCESS);
                const int jobId = StartDocW(dc, &info);
                if (jobId == SP_USERABORT || (jobId <= 0 && GetLastError() == ERROR_CANCELLED)) { return; }
                CheckPrintResult(jobId > 0, "Couldn't start the print job");
                started = true;
            }

            SetLastError(ERROR_SUCCESS);
            CheckPrintResult(StartPage(dc) > 0, "Couldn't start a printed page");
            for (int top = 0; top < layout.rasterHeight;)
            {
                if (cancelled.load(std::memory_order_acquire)) { return; }
                const PrintBand band{ top, (std::min)(bandRows, layout.rasterHeight - top) };
                const auto pixmap = page.RenderBand(layout, band);
                if (cancelled.load(std::memory_order_acquire)) { return; }
                WriteBand(dc, layout, band, *pixmap);
                top += band.height;
            }
            SetLastError(ERROR_SUCCESS);
            CheckPrintResult(EndPage(dc) > 0, "Couldn't finish a printed page");
        }
        if (cancelled.load(std::memory_order_acquire)) { return; }
        SetLastError(ERROR_SUCCESS);
        CheckPrintResult(EndDoc(dc) > 0, "Couldn't finish the print job");
        abortJob.release();
    }
}
