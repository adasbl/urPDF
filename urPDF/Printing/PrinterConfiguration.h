#pragma once
#include "Printing/GdiPrintJob.h"
#include <array>

namespace urpdf
{
    using DeviceMode = std::vector<unsigned char>;
    struct PrinterList
    {
        std::vector<std::wstring> names;
        std::wstring preferred;
    };
    struct Paper
    {
        short id;
        std::wstring name;
        POINT size;
    };
    struct PrinterConfiguration
    {
        std::wstring name;
        DeviceMode mode;
        std::vector<Paper> papers;
        bool color{}, duplex{}, collate{}, automatic{true}, gray{}, adjusted{};
        int copies{1};
        std::array<DeviceMode, 2> variants;
        std::array<PrintDeviceMetrics, 2> metrics{};
        std::array<bool, 2> estimated{};
        DEVMODEW& data() { return *reinterpret_cast<DEVMODEW*>(mode.data()); }
    };
    PrinterList EnumeratePrinters();
    PrinterConfiguration ConfigurePrinter(PrinterConfiguration config);
    bool PrinterProperties(HWND owner, PrinterConfiguration& config);
    GdiPrintSettings PreparePrinter(PrinterConfiguration config);
}
