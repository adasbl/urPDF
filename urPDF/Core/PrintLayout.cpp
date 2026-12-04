#include "PrintLayout.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace
{
    void SkipSpace(std::wstring_view& text)
    {
        const auto start = text.find_first_not_of(L" \t\r\n");
        text.remove_prefix(start == text.npos ? text.size() : start);
    }

    bool TakeSeparator(std::wstring_view& text, wchar_t separator)
    {
        SkipSpace(text);
        if (text.empty() || text.front() != separator) { return false; }
        text.remove_prefix(1);
        return true;
    }

    int ReadPageNumber(std::wstring_view& text, int pageCount)
    {
        SkipSpace(text);
        int page = 0;
        while (!text.empty() && text.front() >= L'0' && text.front() <= L'9')
        {
            const int digit = text.front() - L'0';
            if (page > pageCount / 10 || (page == pageCount / 10 && digit > pageCount % 10)) { return 0; }
            page = page * 10 + digit;
            text.remove_prefix(1);
        }
        return page;
    }

    bool ValidAxis(int dpi, int paper, int offset, int printable)
    {
        return dpi > 0 && paper > 0 && offset >= 0 && printable > 0 && printable <= paper - offset;
    }

    struct AxisLayout
    {
        int start, length, rasterLength;
        double scale, translate;
    };

    AxisLayout LayoutAxis(double origin, double extent, double scale, int printable, int dpi, bool center)
    {
        const double deviceExtent = extent * scale;
        if (!std::isfinite(deviceExtent) || !(scale > 0))
        {
            throw std::invalid_argument("The PDF page cannot be scaled for this printer.");
        }
        const double offset = center ? (printable - deviceExtent) / 2 : 0;
        // The printer DC origin is the upper-left corner of the printable area.
        // Clip in that coordinate space before allocating any raster storage.
        const auto start = static_cast<int>(std::floor(std::max(0.0, offset)));
        const auto end = std::max(start + 1,
            static_cast<int>(std::ceil(std::min<double>(printable, offset + deviceExtent))));
        const int length = end - start;
        const double rasterRatio = std::min(1.0, static_cast<double>(urpdf::PrintRasterDpiLimit) / dpi);
        const int rasterLength = static_cast<int>(std::ceil(length * rasterRatio));
        const double rasterPerDevicePixel = static_cast<double>(rasterLength) / length;
        return { start, length, rasterLength, scale * rasterPerDevicePixel,
            (offset - start - origin * scale) * rasterPerDevicePixel };
    }
}

namespace urpdf
{
    std::optional<std::vector<PrintPageRange>> ParsePrintPageRanges(std::wstring_view text, int pageCount)
    {
        if (pageCount <= 0) { return std::nullopt; }
        std::vector<PrintPageRange> result;
        do
        {
            const int first = ReadPageNumber(text, pageCount);
            if (!first) { return std::nullopt; }
            const int last = TakeSeparator(text, L'-') ? ReadPageNumber(text, pageCount) : first;
            if (!last) { return std::nullopt; }
            result.push_back({ first, last });
        } while (TakeSeparator(text, L','));
        if (!text.empty()) { return std::nullopt; }
        return result;
    }

    std::vector<int> SelectPrintPages(std::span<PrintPageRange const> ranges, int pageCount)
    {
        if (pageCount <= 0 || ranges.empty()) { throw std::invalid_argument("There are no pages to print."); }
        std::vector<int> pages;
        std::vector<bool> selected(static_cast<std::size_t>(pageCount));
        for (auto [first, last] : ranges)
        {
            if (first < 1 || first > pageCount || last < 1 || last > pageCount)
            {
                throw std::invalid_argument("The selected print range is outside the document.");
            }
            const int step = first <= last ? 1 : -1;
            for (int page = first;; page += step)
            {
                if (!selected[page - 1])
                {
                    selected[page - 1] = true;
                    pages.push_back(page);
                }
                if (page == last) { break; }
            }
        }
        return pages;
    }

    PrintOrientation NativePrintOrientation(PrintPageBounds const& bounds) noexcept
    {
        return bounds.right - bounds.left > bounds.bottom - bounds.top
            ? PrintOrientation::landscape : PrintOrientation::portrait;
    }

    std::optional<short> MatchPrintPaper(PrintPageBounds const& bounds, std::span<PrintPaperSize const> papers,
        int tolerance) noexcept
    {
        constexpr double tenthsMillimetrePerPoint = 254.0 / 72;
        const double width = (bounds.right - bounds.left) * tenthsMillimetrePerPoint;
        const double height = (bounds.bottom - bounds.top) * tenthsMillimetrePerPoint;
        if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0) { return std::nullopt; }
        const double pageShort = std::min(width, height);
        const double pageLong = std::max(width, height);

        std::optional<short> match;
        double bestError = tolerance;
        for (auto const& paper : papers)
        {
            if (paper.width <= 0 || paper.height <= 0) { continue; }
            const double error = std::max(std::abs(std::min(paper.width, paper.height) - pageShort),
                std::abs(std::max(paper.width, paper.height) - pageLong));
            if (error < bestError || (!match && error <= bestError))
            {
                bestError = error;
                match = paper.id;
            }
        }
        return match;
    }

    PrintPageLayout CalculatePrintPageLayout(PrintPageBounds const& bounds,
        PrintDeviceMetrics const& printer, PrintScale mode, bool center)
    {
        const double width = bounds.right - bounds.left;
        const double height = bounds.bottom - bounds.top;
        if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0
            || !ValidAxis(printer.dpiX, printer.paperWidth, printer.offsetX, printer.printableWidth)
            || !ValidAxis(printer.dpiY, printer.paperHeight, printer.offsetY, printer.printableHeight))
        {
            throw std::invalid_argument("The PDF page or printer dimensions are invalid.");
        }

        constexpr double pointsPerInch = 72;
        const double deviceScaleX = printer.dpiX / pointsPerInch;
        const double deviceScaleY = printer.dpiY / pointsPerInch;
        double pageScale = 1;
        if (mode != PrintScale::actual)
        {
            pageScale = std::min(printer.printableWidth / (width * deviceScaleX),
                printer.printableHeight / (height * deviceScaleY));
            if (mode == PrintScale::shrink) { pageScale = std::min(1.0, pageScale); }
        }

        const auto x = LayoutAxis(bounds.left, width, deviceScaleX * pageScale, printer.printableWidth, printer.dpiX, center);
        const auto y = LayoutAxis(bounds.top, height, deviceScaleY * pageScale, printer.printableHeight, printer.dpiY, center);
        return { x.start, y.start, x.length, y.length, x.rasterLength, y.rasterLength,
            x.scale, y.scale, x.translate, y.translate };
    }

    int PrintBandRowLimit(int rasterWidth, std::size_t byteLimit)
    {
        const auto maxPixels = byteLimit / PrintBytesPerPixel;
        if (rasterWidth <= 0 || static_cast<std::size_t>(rasterWidth) > maxPixels)
        {
            throw std::invalid_argument("The print raster is too wide for the band buffer.");
        }
        const auto maxRows = static_cast<std::size_t>(std::numeric_limits<int>::max());
        return static_cast<int>(std::min(maxPixels / rasterWidth, maxRows));
    }

    int PrintBandDestinationY(PrintPageLayout const& layout, int rasterY) noexcept
    {
        // Adjacent bands share this mapping so rounding cannot leave gaps or overlaps.
        return layout.destinationY + static_cast<int>(std::lround(
            static_cast<double>(rasterY) * layout.destinationHeight / layout.rasterHeight));
    }
}
