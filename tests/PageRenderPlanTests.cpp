#include "CppUnitTest.h"
#include "Rendering/PageRasterBounds.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    using winrt::urPDF::implementation::MakePageRenderPlan;

    TEST_CLASS(PageRenderPlanTests)
    {
    public:
        TEST_METHOD(UsesActualPageSizeZoomAndDpi)
        {
            const fz_rect a4{ 0, 0, 595, 842 };
            const fz_rect a0{ 0, 0, 2384, 3370 };
            auto plan = [](fz_rect page, double zoom, double dpi)
            {
                return MakePageRenderPlan(page, 0, page.x1 * urpdf::DipPerPdfPoint + 2,
                    page.y1 * urpdf::DipPerPdfPoint + 2, zoom, dpi);
            };
            const auto normal = plan(a4, 1, 1);
            const auto large = plan(a0, 1, 1);
            const auto zoomed = plan(a4, 4, 1);
            const auto standardDpi = plan(a4, 2, 1);
            const auto highDpi = plan(a4, 2, 2);
            Assert::IsTrue(normal && large && zoomed && standardDpi && highDpi);
            Assert::IsTrue(normal->mode == urpdf::PageRenderMode::fullPage);
            Assert::AreEqual(urpdf::RenderScaleBucket(urpdf::DipPerPdfPoint * urpdf::RenderSupersampling), normal->targetBucket);
            Assert::IsTrue(large->mode == urpdf::PageRenderMode::tiled);
            Assert::AreEqual(normal->targetBucket, large->targetBucket);
            Assert::IsTrue(zoomed->mode == urpdf::PageRenderMode::tiled);
            Assert::IsTrue(standardDpi->mode == urpdf::PageRenderMode::fullPage);
            Assert::AreEqual(zoomed->targetBucket, highDpi->targetBucket);
            Assert::IsTrue(zoomed->previewBucket == highDpi->previewBucket);
            const auto closer = plan(a0, 4, 1);
            Assert::IsTrue(closer && large->previewBucket && large->previewBucket == closer->previewBucket);
        }

        TEST_METHOD(RoundsOffsetBoundsAfterRotation)
        {
            const auto plan = MakePageRenderPlan({ -1.25f, 2.5f, 98.75f, 202.5f }, -90, 202, 102, 0.8, 1);
            Assert::IsTrue(plan.has_value());
            Assert::AreEqual(2, plan->targetBounds.x0);
            Assert::AreEqual(-99, plan->targetBounds.y0);
            Assert::AreEqual(203, plan->targetBounds.x1);
            Assert::AreEqual(2, plan->targetBounds.y1);
        }

        TEST_METHOD(RejectsInvalidInputAndOutOfRangeRasterCoordinates)
        {
            const fz_rect page{ 0, 0, 100, 100 };
            Assert::IsFalse(MakePageRenderPlan(page, 0, 102, 102, 1e9, 1).has_value());
            Assert::IsFalse(MakePageRenderPlan(page, 0, 102, 102, NAN, 1).has_value());
            Assert::IsFalse(MakePageRenderPlan(page, 0, 102, 102, 1, 0).has_value());
            Assert::IsFalse(MakePageRenderPlan({ 0, 0, 0, 10 }, 0, 102, 102, 1, 1).has_value());
            Assert::IsFalse(MakePageRenderPlan(fz_infinite_rect, 0, 102, 102, 1, 1).has_value());
        }
    };
}
