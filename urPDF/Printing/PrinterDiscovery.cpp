#include "pch.h"
#include "Printing/PrinterConfiguration.h"
#include <winspool.h>

namespace urpdf
{
    PrinterList EnumeratePrinters()
    {
        PrinterList list;
        DWORD bytes = 0, count = 0;
        constexpr DWORD flags = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
        EnumPrintersW(flags, nullptr, 4, nullptr, 0, &bytes, &count);
        if (!bytes) { return list; }
        std::vector<BYTE> buffer(bytes);
        winrt::check_bool(EnumPrintersW(flags, nullptr, 4, buffer.data(), bytes, &bytes, &count));
        auto printers = reinterpret_cast<PRINTER_INFO_4W*>(buffer.data());
        for (DWORD i = 0; i < count; ++i) { list.names.emplace_back(printers[i].pPrinterName); }
        DWORD length = 0;
        GetDefaultPrinterW(nullptr, &length);
        std::vector<wchar_t> name(length);
        if (length && GetDefaultPrinterW(name.data(), &length)) { list.preferred = name.data(); }
        return list;
    }
}
