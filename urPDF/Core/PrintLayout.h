#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vector>
#include <string>
#include <string_view>

namespace urpdf
{
    struct PrintPageRange
    {
        int first;
        int last;
    };

    // Page numbers are one-based. Descending ranges retain their order.
    std::vector<int> SelectPrintPages(std::span<PrintPageRange const> ranges, int pageCount);

    enum class PrintScale { fit, shrink, actual };
    enum class PrintOrientation { portrait, landscape };

    struct PrintPageBounds
    {
        double left, top, right, bottom;
    };

    struct PrintDeviceMetrics
    {
        bool operator==(PrintDeviceMetrics const&) const = default;
        int dpiX, dpiY;
        int paperWidth, paperHeight;
        int offsetX, offsetY;
        int printableWidth, printableHeight;
    };

    // Portrait paper dimensions in tenths of a millimetre, as reported by DeviceCapabilities.
    struct PrintPaperSize
    {
        short id;
        int width, height;
    };

    struct PrintPageLayout
    {
        int destinationX, destinationY;
        int destinationWidth, destinationHeight;
        int rasterWidth, rasterHeight;
        double rasterScaleX, rasterScaleY;
        double rasterTranslateX, rasterTranslateY;
    };

    struct PrintBand
    {
        int top;
        int height;
    };

    inline constexpr int PrintRasterDpiLimit = 600;
    inline constexpr std::size_t PrintBandByteLimit = 16 * 1024 * 1024;
    inline constexpr std::size_t PrintBytesPerPixel = 4;

    inline constexpr int PrintPaperTolerance = 20;

    PrintOrientation NativePrintOrientation(PrintPageBounds const& bounds) noexcept;
    // Returns the closest paper matching the page in either orientation, within the tolerance.
    std::optional<short> MatchPrintPaper(PrintPageBounds const& bounds, std::span<PrintPaperSize const> papers,
        int tolerance = PrintPaperTolerance) noexcept;
    PrintPageLayout CalculatePrintPageLayout(PrintPageBounds const& bounds,
        PrintDeviceMetrics const& printer, PrintScale scale, bool center = true);
    enum class PrintSubset { all, odd, even };
    enum class PrintSelection { all, current, custom };
    struct PrintDialogState
    {
        std::vector<int> pages;
        size_t index{};
        std::wstring error;
        void Resolve(PrintSelection selection, int count, int current, std::wstring_view text, PrintSubset subset);
        bool CanPrint(bool ready, bool busy) const { return ready && !busy && !pages.empty(); }
    };

    struct PreviewLayout
    {
        double width, height, x, y, imageWidth, imageHeight;
        PrintPageLayout raster;
    };
    PreviewLayout PreviewGeometry(PrintPageLayout layout, PrintDeviceMetrics m, double width, double height);

    int PrintBandRowLimit(int rasterWidth, std::size_t byteLimit = PrintBandByteLimit);
    int PrintBandDestinationY(PrintPageLayout const& layout, int rasterY) noexcept;
}
