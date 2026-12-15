#include "CppUnitTest.h"
#include "Rendering/PageRasterBounds.h"
#include "Core/PageCoordinateMapping.h"
#include "Core/PageTileGeometry.h"

#include <cmath>
#include <cstddef>
#include <limits>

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

        TEST_METHOD(MixedBookSpreadKeepsBothBasesWithinASmallCache)
        {
            using namespace urpdf;
            constexpr std::size_t budget = 20u << 20;
            const auto limits = VisiblePageLimits(budget, 2);
            Assert::IsTrue(VisiblePageLimits(256u << 20, 2).threshold == MaxBitmapPixels);
            Assert::IsTrue(VisiblePageLimits(budget, 1).preview == MaxPreviewPixels);
            Assert::IsTrue(VisiblePageLimits(budget, 0).threshold == VisiblePageLimits(budget, 1).threshold);
            std::size_t bytes{};
            for (const fz_rect page : { fz_rect{ 0, 0, 595, 842 }, fz_rect{ 0, 0, 2384, 3370 } })
            {
                const double w = page.x1 * DipPerPdfPoint + 2;
                const double h = page.y1 * DipPerPdfPoint + 2;
                const auto plan = MakePageRenderPlan(page, 0, w, h, 1, 1, limits.threshold, limits.preview).value();
                Assert::IsTrue(plan.targetBucket == MakePageRenderPlan(page, 0, w, h, 1, 1)->targetBucket);
                Assert::IsTrue((plan.mode == PageRenderMode::tiled) == (page.x1 > 1000));
                fz_matrix transform;
                fz_irect box;
                Assert::IsTrue(winrt::urPDF::implementation::MeasurePageRaster(page, 0,
                    plan.previewBucket.value_or(plan.targetBucket), transform, box));
                bytes += BitmapBytesPerPixel * (box.x1 - box.x0) * (box.y1 - box.y0);
            }
            Assert::IsTrue(bytes + 512 * 512 * BitmapBytesPerPixel <= budget);
        }

        TEST_METHOD(DpiChangesKeepTheSameOverlayAnchorAcrossTileGrids)
        {
            constexpr fz_rect sheet{ 0, 0, 2384, 3370 };
            const double w = sheet.x1 * urpdf::DipPerPdfPoint;
            const double h = sheet.y1 * urpdf::DipPerPdfPoint;
            const auto plan = [&](double dpi) { return MakePageRenderPlan(sheet, 0, w + 2, h + 2, 1, dpi).value(); };
            const auto initial = plan(1);
            const int preview = initial.previewBucket.value();
            fz_matrix transform;
            fz_irect box;
            Assert::IsTrue(winrt::urPDF::implementation::MeasurePageRaster(sheet, 0, preview, transform, box));
            const urpdf::PageRasterGeometry displayed{ { 0, 0, sheet.x1, sheet.y1 },
                { transform.a, transform.b, transform.c, transform.d, transform.e, transform.f },
                { box.x0, box.y0, box.x1, box.y1 }, { box.x1 - box.x0, box.y1 - box.y0 } };
            const auto mapping = urpdf::PageCoordinateMapping::TryCreate(displayed, { w, h }).value();
            const auto anchor = mapping.PdfToElementPoint({ 1000, 1200 }).value();
            for (double dpi : { 1.0, 1.5, 2.0, 1.0 })
            {
                const auto target = plan(dpi);
                Assert::IsTrue(target.previewBucket == preview);
                Assert::IsTrue((target.targetBucket == initial.targetBucket) == (dpi == 1.0));
                const auto grid = urpdf::PageTileGrid::TryCreate({ anchor.x, anchor.y, 100, 100 },
                    { 0, 0, w + 2, h + 2 }, displayed, target).value();
                const auto scale = urpdf::RenderScaleForBucket(target.targetBucket);
                const auto tile = grid.Tile(static_cast<int>(1000 * scale / 512), static_cast<int>(1200 * scale / 512)).value();
                const auto rect = urpdf::PlaceTile(tile, tile.renderBounds).value().image;
                const auto& b = tile.renderBounds;
                Assert::AreEqual(anchor.x, rect.x + (1000 * scale - b.x0) * rect.width / (b.x1 - b.x0), 1e-8);
                Assert::AreEqual(anchor.y, rect.y + (1200 * scale - b.y0) * rect.height / (b.y1 - b.y0), 1e-8);
            }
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

        TEST_METHOD(PreviewBudgetCannotExceedThresholdOrDuplicateTarget)
        {
            using namespace urpdf;
            Assert::AreEqual(RenderScaleBucket(std::numeric_limits<float>::denorm_min()), MinRasterBucket);
            const fz_rect page{ 0, 0, 100, 100 };
            for (auto border : { ElementInsets{}, ElementInsets{ 3, 2, 6, 1.5 } })
            {
                const auto plan = MakePageRenderPlan(page, 0, 100 + border.left + border.right,
                    100 + border.top + border.bottom, 0.8, 1, 2500, 20000, border).value();
                Assert::AreEqual(RenderScaleBucket(1), plan.targetBucket);
                Assert::AreEqual(RenderScaleBucket(0.5), plan.previewBucket.value());
            }
            Assert::IsFalse(MakePageRenderPlan(page, 0, 102, 102, 1, 1, 2500, 0).has_value());
        }

        TEST_METHOD(RasterScissorPreservesSinglePixelPrecision)
        {
            fz_matrix transform;
            fz_irect box;
            using winrt::urPDF::implementation::MeasurePageRaster;
            const auto bucket = urpdf::RenderScaleBucket(1);
            Assert::IsTrue(MeasurePageRaster({ 0, 0, 16777216, 200 }, 0, bucket, transform, box));
            Assert::IsFalse(MeasurePageRaster({ 0, 0, 16777218, 200 }, 0, bucket, transform, box));
            Assert::IsFalse(MeasurePageRaster({ -16777218, 0, 0, 200 }, 90, bucket, transform, box));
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
