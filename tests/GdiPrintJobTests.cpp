#include "CppUnitTest.h"
#include "Printing/GdiPrintJob.h"
#include "Printing/PrintRasterizer.h"
#include <wil/resource.h>
#include "PrintTestPdf.h"
#include "TemporaryPdf.h"

#include <cstring>

extern "C" IMAGE_DOS_HEADER __ImageBase;

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        struct TestJob
        {
            TemporaryPdf source{ TwoPagePdf() };
            urpdf::MuPdfRuntime runtime;
            urpdf::PrintJobInput input{ nullptr, L"test", source.Utf8Path(), 2, 1 };
            urpdf::GdiPrintSettings job;
            urpdf::GdiSpoolApi api;
            std::atomic<bool> cancelled{};
            std::string calls;

            TestJob()
            {
                job.dc.reset(CreateCompatibleDC(nullptr));
                job.autoOrientation = job.matchPaper = false;
                job.pages = { 1, 2 };
                job.output = L"test.pdf";
                api.metrics = [](HDC) { return urpdf::PrintDeviceMetrics{72,72,200,300,0,0,200,300}; };
                api.setAbortProc = [](HDC, ABORTPROC) { return 1; };
                api.startDoc = [&](HDC, DOCINFOW const* info)
                {
                    Assert::AreEqual(job.output.c_str(), info->lpszOutput);
                    calls += "start ";
                    return 1;
                };
                api.startPage = [](HDC) { return 1; };
                api.endPage = [&](HDC) { calls += "page "; return 1; };
                api.endDoc = [&](HDC) { calls += "end"; return 1; };
                api.abortDoc = [&](HDC) { calls += "abort"; return 1; };
            }

            void Run(int cancelOnPage = 0)
            {
                urpdf::SpoolGdiPrintJob(runtime, input, job, cancelled,
                    [&](int page, int) { if (page == cancelOnPage) { cancelled = true; } }, api);
            }
        };
    }

    TEST_CLASS(GdiPrintJobTests)
    {
    public:
        TEST_METHOD(MicrosoftPrintToPdfProducesTwoNonBlankPages)
        {
            const TemporaryPdf source(TwoPagePdf());
            const TemporaryPdf output;
            wchar_t module[32768]{};
            const DWORD size = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), module, ARRAYSIZE(module));
            Assert::IsTrue(size && size < ARRAYSIZE(module));
            const auto worker = std::filesystem::path(module).parent_path() / L"urPDF.PrintWorker.exe";
            auto command = L"\"" + worker.wstring() + L"\" \"" + source.Path().wstring() +
                L"\" \"" + output.Path().wstring() + L"\"";
            STARTUPINFOW startup{ sizeof(STARTUPINFOW) };
            PROCESS_INFORMATION process{};
            Assert::IsTrue(CreateProcessW(worker.c_str(), command.data(), nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) != FALSE, L"Could not launch print worker");
            wil::unique_handle handle(process.hProcess), thread(process.hThread);
            if (WaitForSingleObject(handle.get(), 60000) != WAIT_OBJECT_0)
            {
                TerminateProcess(handle.get(), 1);
                WaitForSingleObject(handle.get(), 5000);
                Assert::Fail(L"Microsoft Print to PDF did not finish within 60 seconds");
            }
            DWORD code{};
            Assert::IsTrue(GetExitCodeProcess(handle.get(), &code) != FALSE);
            if (code == 2)
            {
                Logger::WriteMessage("SKIP: Microsoft Print to PDF is unavailable.");
                return;
            }
            Assert::AreEqual(0UL, code, L"Print worker failed");

            // EndDoc can return before the spooler closes the destination.
            bool ready = false;
            for (int attempt = 0; attempt < 150; ++attempt)
            {
                wil::unique_hfile file(CreateFileW(output.Path().c_str(), GENERIC_READ, 0, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
                LARGE_INTEGER bytes{};
                if (file && GetFileSizeEx(file.get(), &bytes) && bytes.QuadPart > 0)
                {
                    ready = true;
                    break;
                }
                file.reset();
                Sleep(100);
            }
            Assert::IsTrue(ready, L"Missing, empty or locked PDF after 15 seconds");
            urpdf::MuPdfRuntime runtime;
            urpdf::PrintRasterDocument document(runtime, output.Utf8Path());
            Assert::AreEqual(2, document.PageCount());
            for (int number : { 1, 2 })
            {
                auto page = document.LoadPage(number);
                auto layout = urpdf::CalculatePrintPageLayout(page.Bounds(),
                    {72,72,256,256,0,0,256,256}, urpdf::PrintScale::fit);
                auto image = page.RenderBand(layout, { 0, layout.rasterHeight }, true);
                int ink = 0;
                for (int y = 0; y < image->h; ++y)
                {
                    auto row = image->samples + y * image->stride;
                    for (int x = 0; x < image->w; ++x) { if (row[x * 4] < 235) { ++ink; } }
                }
                Assert::IsTrue(ink > image->w * image->h / 20, L"Printed page is blank");
            }
        }

        TEST_METHOD(CancelBeforeOpeningDocument)
        {
            TestJob test;
            test.input.documentPath.clear();
            test.cancelled = true;
            test.Run();
            Assert::IsTrue(test.calls.empty());
        }

        TEST_METHOD(ChangedPageCountFailsBeforeSpooling)
        {
            TestJob test;
            ++test.input.pageCount;
            Assert::ExpectException<std::runtime_error>([&] { test.Run(); });
            Assert::IsTrue(test.calls.empty());
        }

        TEST_METHOD(FailedStartNeverAbortsAnUnstartedDocument)
        {
            TestJob test;
            test.api.startDoc = [](HDC, DOCINFOW const*) { SetLastError(ERROR_PRINT_CANCELLED); return SP_ERROR; };
            test.Run();
            test.api.startDoc = [](HDC, DOCINFOW const*) { SetLastError(ERROR_ACCESS_DENIED); return SP_ERROR; };
            Assert::ExpectException<std::system_error>([&] { test.Run(); });
            Assert::IsTrue(test.calls.empty());
        }

        TEST_METHOD(CancelBetweenPagesAbortsOnce)
        {
            TestJob test;
            test.Run(2);
            Assert::AreEqual("start page abort", test.calls.c_str());
        }

        TEST_METHOD(FailedPageAbortsOnce)
        {
            TestJob test;
            test.api.endPage = [](HDC) { SetLastError(ERROR_WRITE_FAULT); return 0; };
            Assert::ExpectException<std::system_error>([&] { test.Run(); });
            Assert::AreEqual("start abort", test.calls.c_str());
        }

        TEST_METHOD(CompletedJobDoesNotAbort)
        {
            TestJob test;
            test.Run();
            Assert::AreEqual("start page page end", test.calls.c_str());
        }

        TEST_METHOD(ReadPrinterPapersRejectsMismatchedPaperSizeCountBeforeWriting)
        {
            bool wroteSizes = false;
            const auto papers = urpdf::ReadPrinterPapersFromCapabilities([&](WORD capability, void* output) -> int
            {
                if (capability == DC_PAPERS) { return 2; }
                if (capability == DC_PAPERSIZE)
                {
                    if (output != nullptr) { wroteSizes = true; }
                    return 5;
                }
                return -1;
            });

            Assert::IsFalse(wroteSizes);
            Assert::IsTrue(papers.empty());
        }

        TEST_METHOD(ReadPrinterPapersSkipsAllUserDefinedPaperIds)
        {
            const std::array<WORD, 4> ids{ DMPAPER_LETTER, DMPAPER_USER, static_cast<WORD>(DMPAPER_USER + 1), DMPAPER_A4 };
            const std::array<POINT, 4> sizes{ POINT{ 2159, 2794 }, POINT{ 1000, 1000 }, POINT{ 1200, 1200 }, POINT{ 2100, 2970 } };

            const auto papers = urpdf::ReadPrinterPapersFromCapabilities([&](WORD capability, void* output) -> int
            {
                if (capability == DC_PAPERS)
                {
                    if (output != nullptr) { std::memcpy(output, ids.data(), ids.size() * sizeof(WORD)); }
                    return static_cast<int>(ids.size());
                }
                if (capability == DC_PAPERSIZE)
                {
                    if (output != nullptr) { std::memcpy(output, sizes.data(), sizes.size() * sizeof(POINT)); }
                    return static_cast<int>(sizes.size());
                }
                return -1;
            });

            Assert::AreEqual(std::size_t{ 2 }, papers.size());
            Assert::AreEqual(static_cast<short>(DMPAPER_LETTER), papers[0].id);
            Assert::AreEqual(2159, papers[0].width);
            Assert::AreEqual(2794, papers[0].height);
            Assert::AreEqual(static_cast<short>(DMPAPER_A4), papers[1].id);
            Assert::AreEqual(2100, papers[1].width);
            Assert::AreEqual(2970, papers[1].height);
        }
    };
}
