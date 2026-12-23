#include "Printing/PrinterConfiguration.h"
#include "Pdf/MuPdfRuntime.h"
#include <filesystem>
#include <iostream>

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) { return 1; }
    try
    {
        // Never send a test job to the default printer or a different driver with the same queue name.
        urpdf::GdiPrintSettings destination;
        destination.printerName = L"Microsoft Print to PDF";
        urpdf::ReadPrintDestination(destination);
        if (_wcsicmp(destination.driverName.c_str(), L"Microsoft Print To PDF")) { return 2; }

        urpdf::PrinterConfiguration config;
        config.name = destination.printerName;
        auto job = urpdf::PreparePrinter(urpdf::ConfigurePrinter(std::move(config)));
        if (RequiredPrintOutput(job) != urpdf::PrintOutput::pdf) { return 1; }
        job.pages = { 1, 2 };
        job.output = argv[2];
        const auto path = std::filesystem::path(argv[1]).u8string();
        urpdf::PrintJobInput input{ nullptr, L"urPDF regression test",
            { reinterpret_cast<char const*>(path.data()), path.size() }, 2, 1 };
        urpdf::MuPdfRuntime runtime;
        std::atomic<bool> cancelled{};
        urpdf::SpoolGdiPrintJob(runtime, input, job, cancelled, [](int, int) {});
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
