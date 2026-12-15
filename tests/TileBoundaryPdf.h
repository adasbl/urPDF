#pragma once

#include <array>
#include <cstddef>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>

namespace urPDFTests
{
    template<std::size_t N>
    inline std::string BuildRasterTestPdf(std::array<std::string, N> const& objects)
    {
        std::ostringstream pdf;
        pdf.imbue(std::locale::classic());
        pdf << "%PDF-1.4\n";
        std::array<std::streamoff, N> offsets{};
        for (std::size_t i = 0; i < objects.size(); ++i)
        {
            offsets[i] = pdf.tellp();
            pdf << i + 1 << " 0 obj\n" << objects[i] << "\nendobj\n";
        }
        const auto xref = pdf.tellp();
        pdf << "xref\n0 " << N + 1 << "\n0000000000 65535 f \n";
        for (const auto offset : offsets) { pdf << std::setw(10) << std::setfill('0') << offset << " 00000 n \n"; }
        pdf << "trailer\n<< /Size " << N + 1 << " /Root 1 0 R >>\nstartxref\n" << xref << "\n%%EOF\n";
        return pdf.str();
    }

    // At 72 dpi the image spans both 512 px boundaries. The non-square
    // page leaves partial tiles on the right and bottom.
    inline std::string TileBoundaryPdf(bool transparency = false)
    {
        std::string content =
            "q 160 0 0 160 432 176 cm /Im Do Q\n"
            "0 0 0 RG 0.75 w 0 0 m 896 768 l S 0 768 m 896 0 l S\n"
            "2 w 32 640 m 864 640 l S 128 32 m 128 736 l S\n"
            "BT /F 28 Tf 420 540 Td (Across the tile edge) Tj ET\n";
        if (transparency) { content += "q /Half gs 1 0 0 rg 450 90 140 70 re f Q\n"; }
        const std::string pixels = "ff000000ff000000ffffff00>\n";
        const std::array<std::string, 6> objects{
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            std::string("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 896 768] /Resources << ")
                + (transparency ? "/ExtGState << /Half << /ca 0.5 >> >> " : "")
                + "/Font << /F 5 0 R >> /XObject << /Im 6 0 R >> >> /Contents 4 0 R >>",
            "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "endstream",
            "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
            "<< /Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace /DeviceRGB "
            "/BitsPerComponent 8 /Interpolate false /Filter /ASCIIHexDecode /Length "
                + std::to_string(pixels.size()) + " >>\nstream\n" + pixels + "endstream"
        };
        return BuildRasterTestPdf(objects);
    }
}
