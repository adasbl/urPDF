#pragma once
#include "TileBoundaryPdf.h"

namespace urPDFTests
{
    inline std::string PdfStream(std::string const& content)
    {
        return "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "endstream";
    }

    inline std::string TwoPagePdf()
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
}
