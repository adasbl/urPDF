#pragma once

#include <atomic>
#include <filesystem>
#include <fstream>
#include <process.h>
#include <string>
#include <string_view>
#include <system_error>

namespace urPDFTests
{
    // Reserve a private directory even for tests that need a nonexistent file.
    class TemporaryPdf
    {
    public:
        TemporaryPdf()
        {
            static std::atomic<unsigned> serial{};
            const auto root = std::filesystem::temp_directory_path();
            do
            {
                directory = root / ("urPDF-runtime-" + std::to_string(_getpid()) + "-" + std::to_string(++serial));
                path = directory / L"Dokument \u017ad\u017ab\u0142o.pdf";
            } while (!std::filesystem::create_directory(directory));
        }

        explicit TemporaryPdf(std::string_view bytes) : TemporaryPdf()
        {
            std::ofstream file(path, std::ios::binary);
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            file.close();
        }

        TemporaryPdf(TemporaryPdf const&) = delete;
        TemporaryPdf& operator=(TemporaryPdf const&) = delete;

        ~TemporaryPdf()
        {
            std::error_code error;
            std::filesystem::remove(path, error);
            std::filesystem::remove(directory, error);
        }

        std::filesystem::path const& Path() const noexcept { return path; }

        std::string Utf8Path() const
        {
            const auto text = path.u8string();
            return { reinterpret_cast<char const*>(text.data()), text.size() };
        }

    private:
        std::filesystem::path directory, path;
    };
}
