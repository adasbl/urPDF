#include "pch.h"
#include "Printing/PrinterConfiguration.h"
#include <winspool.h>
#include <wil/resource.h>
#include <algorithm>
#include <stdexcept>

namespace urpdf
{
    namespace
    {
        bool Normalize(PrinterConfiguration& c, HWND owner = nullptr)
        {
            HANDLE printer{};
            winrt::check_bool(OpenPrinterW(c.name.data(), &printer, nullptr));
            auto close = wil::scope_exit([&] { ClosePrinter(printer); });
            const auto bytes = DocumentPropertiesW(nullptr, printer, c.name.data(), nullptr, nullptr, 0);
            if (bytes < static_cast<LONG>(sizeof(DEVMODEW))) { throw std::runtime_error("Invalid printer configuration"); }
            DeviceMode result(bytes);
            auto out = reinterpret_cast<DEVMODEW*>(result.data());
            DWORD flags = DM_OUT_BUFFER;
            if (!c.mode.empty()) { flags |= DM_IN_BUFFER; }
            if (owner) { flags |= DM_IN_PROMPT; }
            auto status = DocumentPropertiesW(owner, printer, c.name.data(), out,
                c.mode.empty() ? nullptr : &c.data(), flags);
            if (owner && status == IDCANCEL) { return false; }
            if (status != IDOK || out->dmSize + out->dmDriverExtra > bytes)
            {
                throw std::runtime_error("Printer settings rejected");
            }
            c.mode = std::move(result);
            return true;
        }
    }

    bool PrinterProperties(HWND owner, PrinterConfiguration& c)
    {
        const auto orientation = c.data().dmOrientation;
        const auto color = c.data().dmColor;
        if (!Normalize(c, owner)) { return false; }
        if (orientation != c.data().dmOrientation) { c.automatic = false; }
        if ((c.data().dmFields & DM_COLOR) && color != c.data().dmColor)
        {
            c.gray = c.data().dmColor == DMCOLOR_MONOCHROME;
        }
        return true;
    }

    PrinterConfiguration ConfigurePrinter(PrinterConfiguration c)
    {
        const bool initial = c.mode.empty();
        const DEVMODEW requested = initial ? DEVMODEW{} : c.data();
        Normalize(c);
        auto& m = c.data();
        c.adjusted = !initial && (requested.dmPaperSize != m.dmPaperSize ||
            requested.dmCopies != m.dmCopies || requested.dmCollate != m.dmCollate ||
            requested.dmOrientation != m.dmOrientation || requested.dmDuplex != m.dmDuplex ||
            (!c.gray && requested.dmColor != m.dmColor));
        auto cap = [&](WORD key, void* output = nullptr)
        {
            return DeviceCapabilitiesW(c.name.c_str(), nullptr, key, static_cast<wchar_t*>(output), &m);
        };
        const int color = cap(DC_COLORDEVICE);
        c.color = color == 1 || (color < 0 && (!(m.dmFields & DM_COLOR) || m.dmColor == DMCOLOR_COLOR));
        c.duplex = cap(DC_DUPLEX) == 1 && (m.dmFields & DM_DUPLEX);
        c.collate = cap(DC_COLLATE) == 1 && (m.dmFields & DM_COLLATE);
        c.copies = m.dmFields & DM_COPIES ? std::clamp(cap(DC_COPIES), 1, 32767) : 1;
        // MuPDF can produce grayscale even if the driver only accepts color input.
        if (initial || !c.gray) { c.gray = (m.dmFields & DM_COLOR) && m.dmColor == DMCOLOR_MONOCHROME; }
        c.gray |= !c.color;
        c.papers.clear();
        const int count = cap(DC_PAPERS);
        if (count > 0 && count == cap(DC_PAPERNAMES) && count == cap(DC_PAPERSIZE))
        {
            std::vector<WORD> ids(count);
            std::vector<POINT> sizes(count);
            std::vector<wchar_t> names(size_t(count) * 64);
            if (cap(DC_PAPERS, ids.data()) == count && cap(DC_PAPERSIZE, sizes.data()) == count &&
                cap(DC_PAPERNAMES, names.data()) == count)
            {
                for (int i = 0; i < count; ++i)
                {
                    if (ids[i] == DMPAPER_USER) { continue; }
                    auto name = names.data() + size_t(i) * 64;
                    c.papers.push_back({short(ids[i]), std::wstring(name, wcsnlen(name, 64)), sizes[i]});
                }
            }
        }
        auto paper = std::find_if(c.papers.begin(), c.papers.end(), [&](auto& p) { return p.id == m.dmPaperSize; });
        if (paper == c.papers.end())
        {
            c.papers.push_back({m.dmPaperSize, L"Printer default / custom", {m.dmPaperWidth, m.dmPaperLength}});
            paper = c.papers.end() - 1;
        }
        for (int i = 0; i < 2; ++i)
        {
            if (i == 1 && (!c.automatic || !(m.dmFields & DM_ORIENTATION)))
            {
                c.metrics[1] = c.metrics[0];
                c.estimated[1] = c.estimated[0];
                c.variants[1] = c.variants[0];
                break;
            }
            PrinterConfiguration variant;
            variant.name = c.name;
            variant.mode = c.mode;
            if (c.automatic && (m.dmFields & DM_ORIENTATION) && m.dmOrientation != i + 1)
            {
                variant.data().dmOrientation = short(i + 1);
                Normalize(variant);
                auto& v = variant.data();
                if (v.dmPaperSize != m.dmPaperSize || v.dmCopies != m.dmCopies || v.dmDuplex != m.dmDuplex ||
                    v.dmCollate != m.dmCollate || v.dmOrientation != i + 1)
                {
                    throw std::runtime_error("Printer rejected automatic orientation");
                }
            }
            c.variants[i] = std::move(variant.mode);
            auto mode = reinterpret_cast<DEVMODEW*>(c.variants[i].data());
            std::unique_ptr<std::remove_pointer_t<HDC>, PrinterDcDeleter> ic(
                CreateICW(L"WINSPOOL", c.name.c_str(), nullptr, mode));
            auto caps = [&](int key) { return GetDeviceCaps(ic.get(), key); };
            c.estimated[i] = !ic || !caps(PHYSICALWIDTH) || !caps(PHYSICALHEIGHT) || !caps(HORZRES) || !caps(VERTRES);
            if (!c.estimated[i])
            {
                c.metrics[i] = {caps(LOGPIXELSX), caps(LOGPIXELSY), caps(PHYSICALWIDTH), caps(PHYSICALHEIGHT),
                    caps(PHYSICALOFFSETX), caps(PHYSICALOFFSETY), caps(HORZRES), caps(VERTRES)};
            }
            else
            {
                auto [w,h] = paper->size;
                if (mode->dmOrientation == DMORIENT_LANDSCAPE) { std::swap(w,h); }
                c.metrics[i] = {254,254,int(w),int(h),50,50,int(w)-100,int(h)-100};
            }
        }
        return c;
    }

    GdiPrintSettings PreparePrinter(PrinterConfiguration c)
    {
        GdiPrintSettings job;
        job.printerName = c.name;
        job.autoOrientation = false;
        job.matchPaper = false;
        job.grayscale = c.gray;
        job.dc.reset(CreateDCW(L"WINSPOOL", c.name.c_str(), nullptr, &c.data()));
        winrt::check_bool(job.dc.get() != nullptr);
        if (c.automatic && (c.data().dmFields & DM_ORIENTATION)) { job.variants = std::move(c.variants); }
        return job;
    }
}
