#pragma once

#include "Core/PrintLayout.h"

#include <windows.h>

#include <atomic>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>

namespace urpdf
{
    class MuPdfRuntime;
    class AutoPaperResolver;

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
        std::wstring driverName;
        bool printToFile{};
        std::wstring output;
        std::vector<PrintPageRange> ranges;
        PrintScale scale{ PrintScale::fit };
        std::vector<int> pages;
        std::array<std::vector<unsigned char>, 2> variants;
        std::shared_ptr<AutoPaperResolver> autoPaper;
        bool grayscale{};
        bool center{ true };
        bool autoOrientation{ true };
        bool matchPaper{ true };
    };

    enum class PrintOutput { direct, pdf, xps, openXps, file };

    inline PrintOutput RequiredPrintOutput(GdiPrintSettings const& job)
    {
        if (!job.output.empty()) { return PrintOutput::direct; }
        auto const& driver = job.driverName.empty() ? job.printerName : job.driverName;
        if (!_wcsicmp(driver.c_str(), L"Microsoft Print to PDF")) { return PrintOutput::pdf; }
        if (!_wcsicmp(driver.c_str(), L"Microsoft XPS Document Writer v4")) { return PrintOutput::openXps; }
        if (!_wcsicmp(driver.c_str(), L"Microsoft XPS Document Writer")) { return PrintOutput::xps; }
        if (job.printToFile || !_wcsicmp(job.printerPort.c_str(), L"FILE:") ||
            !_wcsicmp(job.printerPort.c_str(), L"PORTPROMPT:")) { return PrintOutput::file; }
        return PrintOutput::direct;
    }

    void ReadPrintDestination(GdiPrintSettings& job);

    inline bool PrintStartCancelled(int jobId, DWORD error) noexcept
    {
        return jobId == SP_USERABORT ||
            (jobId <= 0 && (error == ERROR_CANCELLED || error == ERROR_PRINT_CANCELLED));
    }

    using PrintProgress = std::function<void(int page, int total)>;

    std::optional<GdiPrintSettings> ShowGdiPrintDialog(PrintJobInput const& input);
    struct GdiSpoolApi
    {
        std::function<int(HDC, ABORTPROC)> setAbortProc{ SetAbortProc };
        std::function<int(HDC, DOCINFOW const*)> startDoc{ StartDocW };
        std::function<int(HDC)> startPage{ StartPage }, endPage{ EndPage }, endDoc{ EndDoc }, abortDoc{ AbortDoc };
        std::function<PrintDeviceMetrics(HDC)> metrics;
    };

    using DeviceCapabilitiesFn = std::function<int(WORD capability, void* output)>;
    std::vector<PrintPaperSize> ReadPrinterPapersFromCapabilities(DeviceCapabilitiesFn const& query);

    void SpoolGdiPrintJob(MuPdfRuntime& runtime, PrintJobInput const& input, GdiPrintSettings const& settings,
        std::atomic<bool> const& cancelled, PrintProgress const& progress, GdiSpoolApi const& api = {});
}
