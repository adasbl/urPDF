#pragma once
#include "Printing/GdiPrintJob.h"
#include <algorithm>
#include <array>
#include <map>
#include <mutex>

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
    enum class PaperMode { printerDefault, matchPage, manual };

    struct PrinterConfiguration
    {
        std::wstring name;
        DeviceMode mode;
        DEVMODEW defaultPaper{};
        std::wstring defaultPaperName;
        PaperMode paperMode{PaperMode::printerDefault};
        std::shared_ptr<AutoPaperResolver> autoPaper;
        std::vector<Paper> papers;
        bool color{}, duplex{}, collate{}, automatic{true}, gray{}, adjusted{};
        int copies{1};
        std::array<DeviceMode, 2> variants;
        std::array<PrintDeviceMetrics, 2> metrics{};
        std::array<bool, 2> estimated{};
        DEVMODEW const& data() const { return *reinterpret_cast<DEVMODEW const*>(mode.data()); }
        DEVMODEW& data() { return *reinterpret_cast<DEVMODEW*>(mode.data()); }
    };
    // A snapshot shared by the preview and spooler for one accepted driver configuration.
    class AutoPaperResolver
    {
    public:
        explicit AutoPaperResolver(PrinterConfiguration const& defaults);
        // An empty result uses the original printer defaults, including custom forms.
        std::shared_ptr<const PrinterConfiguration> Resolve(PrintPageBounds const& bounds);
    private:
        PrinterConfiguration m_defaults;
        std::vector<PrintPaperSize> m_sizes;
        std::mutex m_mutex;
        std::map<short, std::shared_ptr<const PrinterConfiguration>> m_cache;
    };

    inline void SelectPaper(PrinterConfiguration& c, PaperMode mode, short id = 0)
    {
        auto& m = c.data();
        c.paperMode = mode;
        c.autoPaper.reset();
        constexpr DWORD fields = DM_PAPERSIZE | DM_PAPERWIDTH | DM_PAPERLENGTH | DM_FORMNAME;
        m.dmFields &= ~fields;
        if (mode == PaperMode::manual)
        {
            m.dmFields |= DM_PAPERSIZE;
            m.dmPaperSize = id;
            return;
        }
        // Restore only the original paper fields. Preserve other choices and driver-private data.
        auto const& original = c.defaultPaper;
        m.dmFields |= original.dmFields & fields;
        m.dmPaperSize = original.dmPaperSize;
        m.dmPaperWidth = original.dmPaperWidth;
        m.dmPaperLength = original.dmPaperLength;
        std::copy_n(original.dmFormName, CCHFORMNAME, m.dmFormName);
    }

    PrinterList EnumeratePrinters();
    PrinterConfiguration ConfigurePrinter(PrinterConfiguration config);
    bool PrinterProperties(HWND owner, PrinterConfiguration& config);
    GdiPrintSettings PreparePrinter(PrinterConfiguration config);
}
