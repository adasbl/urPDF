#include "CppUnitTest.h"
#include "Core/PreviewQueue.h"
#include "Core/PrintLayout.h"
#include "Printing/PrinterConfiguration.h"

#include <algorithm>
#include <stdexcept>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    TEST_CLASS(PrintLayoutTests)
    {
    public:
        TEST_METHOD(PrintStartOnlyTreatsCancelledFailuresAsCancellation)
        {
            using urpdf::PrintStartCancelled;
            Assert::IsTrue(PrintStartCancelled(SP_USERABORT, ERROR_SUCCESS));
            Assert::IsTrue(PrintStartCancelled(0, ERROR_CANCELLED));
            Assert::IsTrue(PrintStartCancelled(SP_ERROR, ERROR_PRINT_CANCELLED));
            Assert::IsFalse(PrintStartCancelled(42, ERROR_PRINT_CANCELLED));
            Assert::IsFalse(PrintStartCancelled(SP_ERROR, ERROR_ACCESS_DENIED));
            Assert::IsFalse(PrintStartCancelled(0, ERROR_SUCCESS));
        }

        TEST_METHOD(PrintOutputUsesDriverAndPortInsteadOfQueueNameAlone)
        {
            using urpdf::PrintOutput;
            urpdf::GdiPrintSettings job;
            job.printerName = L"Renamed printer";
            job.printerPort = L"USB001";
            Assert::IsTrue(RequiredPrintOutput(job) == PrintOutput::direct);
            job.printToFile = true;
            Assert::IsTrue(RequiredPrintOutput(job) == PrintOutput::file);
            job.printToFile = false;
            job.printerPort = L"file:";
            Assert::IsTrue(RequiredPrintOutput(job) == PrintOutput::file);
            job.printerPort = L"PORTPROMPT:";
            Assert::IsTrue(RequiredPrintOutput(job) == PrintOutput::file);
            job.driverName = L"Microsoft XPS Document Writer";
            Assert::IsTrue(RequiredPrintOutput(job) == PrintOutput::xps);
            job.driverName += L" v4";
            Assert::IsTrue(RequiredPrintOutput(job) == PrintOutput::openXps);
            job.driverName = L"Microsoft Print To PDF";
            Assert::IsTrue(RequiredPrintOutput(job) == PrintOutput::pdf);
            job.output = L"output.pdf";
            Assert::IsTrue(RequiredPrintOutput(job) == PrintOutput::direct);
        }

        TEST_METHOD(PreviewCoalescesChangesAndRecoversAfterFailure)
        {
            using Queue = urpdf::PreviewQueue<int>;
            Queue queue;
            Assert::IsTrue(queue.Submit(1));
            Assert::IsFalse(queue.Submit(2));
            Assert::IsFalse(queue.Submit(3));
            Assert::IsTrue(queue.Finish(1, true) == Queue::Action::render);
            Assert::AreEqual(3, queue.Latest());
            Assert::IsTrue(queue.Finish(3, false) == Queue::Action::publish);
            Assert::IsTrue(queue.Submit(3));
            queue.Clear();
            Assert::IsTrue(queue.Finish(3, true) == Queue::Action::discard);
            Assert::IsTrue(queue.Submit(4));
            Assert::IsTrue(queue.Finish(4, true) == Queue::Action::publish);
            Assert::IsFalse(queue.Submit(4));
        }

        TEST_METHOD(CustomSelectionAndNavigation)
        {
            using namespace urpdf;
            PrintDialogState s;
            s.Resolve(PrintSelection::custom, 7, 1, L"5-3, 1,7,5", PrintSubset::odd);
            Assert::IsTrue(s.pages == std::vector<int>{5,3,1,7});
            s.index = 2;
            s.Resolve(PrintSelection::all, 7, 1, {}, PrintSubset::all);
            Assert::IsTrue(s.index == 0);
            for (auto bad : {L"", L"0", L"1-", L"-3", L"1,,2", L"99999999999999", L"8"})
            {
                s.Resolve(PrintSelection::custom, 7, 1, bad, PrintSubset::all);
                Assert::IsFalse(s.CanPrint(true, false));
            }
            s.Resolve(PrintSelection::all, 1, 1, {}, PrintSubset::even);
            Assert::IsTrue(s.pages.empty());
            s.Resolve(PrintSelection::custom, 7, 1, L"1-5,3-7", PrintSubset::even);
            Assert::IsTrue(s.pages == std::vector<int>{2,4,6});
            Assert::IsFalse(s.CanPrint(false, false));
            Assert::IsFalse(s.CanPrint(true, true));
            s.Resolve(PrintSelection::current, 7, 6, {}, PrintSubset::all);
            Assert::IsTrue(s.pages == std::vector<int>{6});
        }

        TEST_METHOD(PreviewHonorsPhysicalOffsetsAndMemoryBudget)
        {
            using namespace urpdf;
            PrintDeviceMetrics m{600,1200,6000,12000,60,240,5800,11000};
            auto l = CalculatePrintPageLayout({10,10,900,900}, m, PrintScale::actual);
            auto v = PreviewGeometry(l,m,1000,2000);
            Assert::AreEqual(10.,v.x,0.01);
            Assert::AreEqual(20.,v.y,0.01);
            Assert::AreEqual(v.width,v.height,0.01);
            v = PreviewGeometry(l,m,10000,10000);
            Assert::IsTrue(v.raster.rasterHeight <= PrintBandRowLimit(v.raster.rasterWidth));
        }

        TEST_METHOD(SelectsAscendingAndDescendingRangesOnce)
        {
            const std::vector<urpdf::PrintPageRange> ranges{ { 1, 3 }, { 5, 5 }, { 10, 8 }, { 2, 2 } };
            Assert::IsTrue(urpdf::SelectPrintPages(ranges, 10) == std::vector<int>{ 1, 2, 3, 5, 10, 9, 8 });

            const std::vector<urpdf::PrintPageRange> all{ { 1, 3 } };
            const std::vector<urpdf::PrintPageRange> current{ { 2, 2 } };
            Assert::IsTrue(urpdf::SelectPrintPages(all, 3) == std::vector<int>{ 1, 2, 3 });
            Assert::IsTrue(urpdf::SelectPrintPages(current, 3) == std::vector<int>{ 2 });
        }

        TEST_METHOD(RejectsEmptyOrOutOfBoundsRanges)
        {
            Assert::ExpectException<std::invalid_argument>([] { urpdf::SelectPrintPages({}, 10); });
            Assert::ExpectException<std::invalid_argument>([]
                {
                    const std::vector<urpdf::PrintPageRange> ranges{ { 1, 11 } };
                    urpdf::SelectPrintPages(ranges, 10);
                });
        }

        TEST_METHOD(FitsAndCentersAtAsymmetricPrinterDpi)
        {
            const urpdf::PrintDeviceMetrics printer{ 144, 288, 852, 1300, 36, 100, 720, 1080 };
            const urpdf::PrintPageBounds page{ 10, 20, 154, 92 };
            Assert::IsTrue(urpdf::NativePrintOrientation(page) == urpdf::PrintOrientation::landscape);
            const auto fit = urpdf::CalculatePrintPageLayout(page, printer, urpdf::PrintScale::fit);
            Assert::AreEqual(0, fit.destinationX);
            Assert::AreEqual(180, fit.destinationY);
            Assert::AreEqual(720, fit.destinationWidth);
            Assert::AreEqual(720, fit.destinationHeight);
            Assert::AreEqual(5.0, fit.rasterScaleX, 0.0001);
            Assert::AreEqual(10.0, fit.rasterScaleY, 0.0001);
            Assert::AreEqual(-50.0, fit.rasterTranslateX, 0.0001);
            Assert::AreEqual(-200.0, fit.rasterTranslateY, 0.0001);

            const auto shrink = urpdf::CalculatePrintPageLayout(page, printer, urpdf::PrintScale::shrink);
            Assert::AreEqual(216, shrink.destinationX);
            Assert::AreEqual(396, shrink.destinationY);
            Assert::AreEqual(288, shrink.destinationWidth);
            Assert::AreEqual(288, shrink.destinationHeight);
        }

        TEST_METHOD(ClipsActualSizeAndShrinksOversizedPages)
        {
            const urpdf::PrintDeviceMetrics printer{ 144, 288, 852, 1300, 36, 100, 720, 1080 };
            const urpdf::PrintPageBounds page{ 0, 0, 500, 600 };
            Assert::IsTrue(urpdf::NativePrintOrientation(page) == urpdf::PrintOrientation::portrait);
            const auto actual = urpdf::CalculatePrintPageLayout(page, printer, urpdf::PrintScale::actual);
            Assert::AreEqual(720, actual.destinationWidth);
            Assert::AreEqual(1080, actual.destinationHeight);
            Assert::AreEqual(-140.0, actual.rasterTranslateX, 0.0001);
            Assert::AreEqual(-660.0, actual.rasterTranslateY, 0.0001);

            const auto shrink = urpdf::CalculatePrintPageLayout(page, printer, urpdf::PrintScale::shrink, false);
            Assert::AreEqual(0, shrink.destinationX);
            Assert::AreEqual(0, shrink.destinationY);
            Assert::AreEqual(450, shrink.destinationWidth);
            Assert::AreEqual(1080, shrink.destinationHeight);
            Assert::AreEqual(0.0, shrink.rasterTranslateX, 0.0001);
        }

        TEST_METHOD(PaperSelectionRestoresPrinterFormWithoutChangingOtherOptions)
        {
            using namespace urpdf;
            PrinterConfiguration printer;
            Assert::IsTrue(printer.paperMode == PaperMode::printerDefault);
            printer.mode.resize(sizeof(DEVMODEW) + 1);
            printer.mode.back() = 42;
            auto& m = printer.data();
            m.dmFields = DM_PAPERWIDTH | DM_PAPERLENGTH | DM_FORMNAME | DM_ORIENTATION;
            m.dmPaperSize = DMPAPER_USER;
            m.dmPaperWidth = 1800;
            m.dmPaperLength = 2200;
            wcscpy_s(m.dmFormName, L"Custom form");
            printer.defaultPaper = m;
            m.dmOrientation = DMORIENT_LANDSCAPE;

            for (auto mode : { PaperMode::matchPage, PaperMode::printerDefault })
            {
                SelectPaper(printer, PaperMode::manual, DMPAPER_A4);
                Assert::IsTrue(m.dmFields == (DM_PAPERSIZE | DM_ORIENTATION));
                Assert::IsTrue(m.dmPaperSize == DMPAPER_A4);
                m.dmFormName[0] = 0;
                m.dmPaperWidth = m.dmPaperLength = 0;
                SelectPaper(printer, mode);
                Assert::IsTrue(printer.paperMode == mode);
                Assert::IsTrue(m.dmFields == printer.defaultPaper.dmFields);
                Assert::IsTrue(m.dmPaperSize == DMPAPER_USER && m.dmPaperWidth == 1800 && m.dmPaperLength == 2200);
                Assert::AreEqual(L"Custom form", m.dmFormName);
                Assert::IsTrue(m.dmOrientation == DMORIENT_LANDSCAPE && printer.mode.back() == 42);
            }
        }

        TEST_METHOD(MatchesPrinterPaperInEitherOrientation)
        {
            const std::vector<urpdf::PrintPaperSize> papers{
                { 1, 2159, 2794 }, { 5, 2159, 3556 }, { 8, 2970, 4200 }, { 9, 2100, 2970 }, { 10, 2100, 2970 }, { 11, 1480, 2100 } };
            Assert::AreEqual(9, static_cast<int>(*urpdf::MatchPrintPaper({ 0, 0, 595, 842 }, papers)));
            Assert::AreEqual(9, static_cast<int>(*urpdf::MatchPrintPaper({ 0, 0, 842, 595 }, papers)));
            Assert::AreEqual(1, static_cast<int>(*urpdf::MatchPrintPaper({ 0, 0, 612, 792 }, papers)));
            Assert::AreEqual(5, static_cast<int>(*urpdf::MatchPrintPaper({ 0, 0, 1008, 612 }, papers)));
            Assert::AreEqual(11, static_cast<int>(*urpdf::MatchPrintPaper({ 10, 10, 430, 605 }, papers)));
            Assert::IsFalse(urpdf::MatchPrintPaper({ 0, 0, 500, 500 }, papers).has_value());
            Assert::IsFalse(urpdf::MatchPrintPaper({ 0, 0, 0, 842 }, papers).has_value());
            Assert::IsFalse(urpdf::MatchPrintPaper({ 0, 0, 595, 842 }, {}).has_value());
        }

        TEST_METHOD(CappedRasterBandsCoverEveryDestinationRow)
        {
            const urpdf::PrintDeviceMetrics printer{ 900, 1200, 10000, 10800, 200, 300, 9599, 9999 };
            const auto layout = urpdf::CalculatePrintPageLayout(
                { 0, 0, 955, 672 }, printer, urpdf::PrintScale::actual);
            Assert::AreEqual(9599, layout.destinationWidth);
            Assert::AreEqual(9999, layout.destinationHeight);
            Assert::AreEqual(6400, layout.rasterWidth);
            Assert::AreEqual(5000, layout.rasterHeight);

            const int rows = urpdf::PrintBandRowLimit(layout.rasterWidth);
            Assert::IsTrue(rows < layout.rasterHeight);
            Assert::IsTrue(static_cast<std::size_t>(rows) * layout.rasterWidth * urpdf::PrintBytesPerPixel <= urpdf::PrintBandByteLimit);
            int previousEnd = layout.destinationY;
            for (int top = 0; top < layout.rasterHeight;)
            {
                const int height = (std::min)(rows, layout.rasterHeight - top);
                Assert::AreEqual(previousEnd, urpdf::PrintBandDestinationY(layout, top));
                const int end = urpdf::PrintBandDestinationY(layout, top + height);
                Assert::IsTrue(end > previousEnd);
                previousEnd = end;
                top += height;
            }
            Assert::AreEqual(layout.destinationY + layout.destinationHeight, previousEnd);
            Assert::ExpectException<std::invalid_argument>([] { urpdf::PrintBandRowLimit(3, 11); });
        }
    };
}
