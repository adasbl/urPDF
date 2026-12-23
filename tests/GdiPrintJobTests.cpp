#include "CppUnitTest.h"
#include "Printing/GdiPrintJob.h"
#include "Pdf/MuPdfRuntime.h"
#include "PrintTestPdf.h"
#include "TemporaryPdf.h"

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
    };
}
