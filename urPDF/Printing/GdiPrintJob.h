#pragma once

#include "Core/PrintLayout.h"

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>

namespace urpdf
{
    class MuPdfRuntime;

    struct PrintJobInput
    {
        HWND hwnd;
        std::wstring documentTitle;
        std::string documentPath;
        int pageCount;
        int currentPage;
    };

    struct PrinterDcDeleter
    {
        void operator()(HDC dc) const noexcept { DeleteDC(dc); }
    };

    struct GlobalMemoryDeleter
    {
        void operator()(HGLOBAL memory) const noexcept { GlobalFree(memory); }
    };

    struct GdiPrintSettings
    {
        std::unique_ptr<std::remove_pointer_t<HDC>, PrinterDcDeleter> dc;
        std::unique_ptr<std::remove_pointer_t<HGLOBAL>, GlobalMemoryDeleter> deviceMode;
        std::wstring printerName;
        std::wstring printerPort;
        std::wstring output;
        std::vector<PrintPageRange> ranges;
        PrintScale scale{ PrintScale::fit };
        bool center{ true };
        bool autoOrientation{ true };
        bool matchPaper{ true };
    };

    using PrintProgress = std::function<void(int page, int total)>;

    std::optional<GdiPrintSettings> ShowGdiPrintDialog(PrintJobInput const& input);
    void SpoolGdiPrintJob(MuPdfRuntime& runtime, PrintJobInput const& input, GdiPrintSettings const& settings,
        std::atomic<bool> const& cancelled, PrintProgress const& progress);
}
