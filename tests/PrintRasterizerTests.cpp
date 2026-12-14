#include "CppUnitTest.h"
#include "Printing/PrintRasterizer.h"
#include "TileBoundaryPdf.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        std::string PdfStream(std::string const& content)
        {
            return "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "endstream";
        }

        struct PrintFixture
        {
            std::filesystem::path path;

            static std::string TwoPagePdf()
            {
                const std::array<std::string, 6> objects{
                    "<< /Type /Catalog /Pages 2 0 R >>",
                    "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
                    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] /Resources << >> /Contents 5 0 R >>",
                    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 160 400] /Rotate 90 /Resources << >> /Contents 6 0 R >>",
                    PdfStream("1 0 0 rg 10 10 90 280 re f\n0 0 1 rg 100 0 80 300 re f\n"),
                    PdfStream("0 1 0 rg 0 0 160 400 re f\n")
                };
                return BuildRasterTestPdf(objects);
            }

            explicit PrintFixture(std::string const& bytes = TwoPagePdf(), const char* name = "urPDF-print-rasterizer-tests.pdf")
                : path(std::filesystem::temp_directory_path() / name)
            {
                std::ofstream file(path, std::ios::binary | std::ios::trunc);
                file.exceptions(std::ios::failbit | std::ios::badbit);
                file << bytes;
            }

            ~PrintFixture()
            {
                std::error_code error;
                std::filesystem::remove(path, error);
            }

            std::string Utf8Path() const
            {
                const auto text = path.u8string();
                return { reinterpret_cast<char const*>(text.data()), text.size() };
            }
        };

        void CheckPixel(fz_pixmap const& pixmap, int x, int y, std::array<unsigned char, 4> expected)
        {
            const auto actual = pixmap.samples + y * pixmap.stride + x * 4;
            for (std::size_t c = 0; c < expected.size(); ++c)
            {
                Assert::AreEqual(static_cast<int>(expected[c]), static_cast<int>(actual[c]));
            }
        }
    }

    TEST_CLASS(PrintRasterizerTests)
    {
    public:
        TEST_METHOD(TileBoundaryFixtureMatchesFullRasterAcrossHorizontalSeam)
        {
            const auto bytes = TileBoundaryPdf();
            Assert::IsTrue(bytes == TileBoundaryPdf());
            const PrintFixture fixture(bytes, "urPDF-tile-boundary-tests.pdf");
            urpdf::MuPdfRuntime runtime;
            urpdf::PrintRasterDocument document(runtime, fixture.Utf8Path());
            const auto page = document.LoadPage(1);
            const urpdf::PrintDeviceMetrics printer{ 72, 72, 896, 768, 0, 0, 896, 768 };
            const auto layout = urpdf::CalculatePrintPageLayout(page.Bounds(), printer, urpdf::PrintScale::actual);
            Assert::AreEqual(896, layout.rasterWidth);
            Assert::AreEqual(768, layout.rasterHeight);
            const auto full = page.RenderBand(layout, { 0, 768 });
            CheckPixel(*full, 480, 480, { 0, 0, 255, 255 });
            CheckPixel(*full, 544, 480, { 0, 255, 0, 255 });
            CheckPixel(*full, 480, 544, { 255, 0, 0, 255 });
            CheckPixel(*full, 544, 544, { 0, 255, 255, 255 });
            for (const auto band : { urpdf::PrintBand{ 0, 512 }, urpdf::PrintBand{ 512, 256 } })
            {
                const auto part = page.RenderBand(layout, band);
                Assert::IsTrue(part->stride == full->stride);
                // Clipping diagonal strokes changes edge antialiasing slightly.
                // MuPDF 1.26.10 differed by up to 23 in the blue channel.
                int changed = 0;
                for (int y = 0; y < part->h; ++y)
                {
                    const auto row = part->samples + y * part->stride;
                    const auto expected = full->samples + (y + part->y) * full->stride;
                    for (int x = 0; x < part->w * 4; x += 4)
                    {
                        if (std::memcmp(row + x, expected + x, 4) == 0) { continue; }
                        ++changed;
                        for (int channel = x; channel < x + 4; ++channel)
                        {
                            Assert::IsTrue(std::abs(row[channel] - expected[channel]) <= 24);
                        }
                    }
                }
                Assert::IsTrue(changed * 100 < part->w * part->h);
            }
        }

        TEST_METHOD(RendersDifferentPagesAndJoinsBandsWithoutSeams)
        {
            const PrintFixture fixture;
            urpdf::MuPdfRuntime runtime;
            urpdf::PrintRasterDocument document(runtime, fixture.Utf8Path());
            Assert::AreEqual(2, document.PageCount());

            const urpdf::PrintDeviceMetrics printer{ 72, 72, 500, 500, 0, 0, 500, 500 };
            const auto first = document.LoadPage(1);
            Assert::IsTrue(urpdf::NativePrintOrientation(first.Bounds()) == urpdf::PrintOrientation::portrait);
            const auto layout = urpdf::CalculatePrintPageLayout(first.Bounds(), printer, urpdf::PrintScale::actual);
            Assert::AreEqual(200, layout.rasterWidth);
            Assert::AreEqual(300, layout.rasterHeight);
            const auto reference = first.RenderBand(layout, { 0, layout.rasterHeight });
            CheckPixel(*reference, 5, 5, { 255, 255, 255, 255 });
            CheckPixel(*reference, 20, 100, { 0, 0, 255, 255 });
            CheckPixel(*reference, 110, 100, { 255, 0, 0, 255 });

            const int rows = urpdf::PrintBandRowLimit(layout.rasterWidth, 200 * 4 * 19);
            for (int top = 0; top < layout.rasterHeight;)
            {
                const int height = (std::min)(rows, layout.rasterHeight - top);
                const auto band = first.RenderBand(layout, { top, height });
                Assert::AreEqual(top, band->y);
                Assert::AreEqual(height, band->h);
                Assert::AreEqual(static_cast<std::ptrdiff_t>(layout.rasterWidth) * 4, band->stride);
                Assert::IsTrue(std::memcmp(band->samples, reference->samples + top * reference->stride,
                    static_cast<std::size_t>(height) * band->stride) == 0);
                top += height;
            }

            const auto second = document.LoadPage(2);
            Assert::IsTrue(urpdf::NativePrintOrientation(second.Bounds()) == urpdf::PrintOrientation::landscape);
            const auto secondLayout = urpdf::CalculatePrintPageLayout(second.Bounds(), printer, urpdf::PrintScale::actual);
            Assert::AreEqual(400, secondLayout.rasterWidth);
            Assert::AreEqual(160, secondLayout.rasterHeight);
            const auto lastBand = second.RenderBand(secondLayout, { 150, 10 });
            CheckPixel(*lastBand, 200, 5, { 0, 255, 0, 255 });
        }
    };
}
