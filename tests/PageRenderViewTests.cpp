#include "CppUnitTest.h"
#include "Core/PageRenderView.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        using namespace urpdf;

        const PageRasterGeometry PreviewGeometry{ { 0, 0, 4096, 4096 }, {},
            { 0, 0, 4096, 4096 }, { 4096, 4096 } };

        PageRenderTarget TargetPage(int index = 0)
        {
            return { { 1, index, 0, RenderScaleBucket(1), PageBitmapKind::preview },
                { 0, 0, 4098, 4098 },
                { PageRenderMode::tiled, RenderScaleBucket(2), { 0, 0, 8192, 8192 }, RenderScaleBucket(1) },
                {}, true };
        }

        PageRenderView ViewAt(double x, double width = 512, TileSize size = { 512, 512 })
        {
            auto page = TargetPage();
            page.options.size = size;
            PageRenderView view;
            view.AddPage({ x, 513, width, 256 }, page, &PreviewGeometry);
            view.Prioritize();
            return view;
        }
    }

    TEST_CLASS(PageRenderViewTests)
    {
    public:
        TEST_METHOD(NeedsMatchingPreviewBeforeRequestingVisibleTiles)
        {
            auto page = TargetPage();
            const urpdf::ViewportGeometry viewport{ 513, 513, 768, 256 };
            urpdf::PageRenderView first;
            first.AddPage(viewport, page, nullptr);
            Assert::IsTrue(first.requests.size() == 1 && first.requests.front().key == page.base);
            auto view = ViewAt(513, 768);
            Assert::IsTrue(view.requests.size() == 16 && view.wanted.size() == 16);
            const auto& center = view.requests[1];
            Assert::IsTrue(center.key.column == 3 && center.key.row == 2);
            Assert::IsTrue(center.key.renderScaleBucket == page.plan.targetBucket);
            Assert::IsTrue(view.requests[3].priority == urpdf::BitmapPriority::visibleTile);
            Assert::IsTrue(view.requests[4].priority == urpdf::BitmapPriority::prefetch);
        }

        TEST_METHOD(AllVisibleBasesPrecedeTilesAndNeighborsOnlyPrefetchTheirBase)
        {
            urpdf::PageRenderView view;
            const urpdf::ViewportGeometry viewport{ 513, 513, 256, 256 };
            view.AddPage(viewport, TargetPage(), &PreviewGeometry);
            auto neighbor = TargetPage(2);
            neighbor.visible = false;
            view.AddPage(viewport, neighbor, &PreviewGeometry);
            auto ordinary = TargetPage(1);
            ordinary.plan.mode = urpdf::PageRenderMode::fullPage;
            ordinary.base.kind = urpdf::PageBitmapKind::fullPage;
            view.AddPage(viewport, ordinary, &PreviewGeometry);
            view.Prioritize();
            Assert::IsTrue(view.requests.size() == 12);
            Assert::IsTrue(view.requests[1].key == ordinary.base);
            Assert::IsTrue(view.requests[2].priority == urpdf::BitmapPriority::visibleTile);
            Assert::IsTrue(view.wanted.at(neighbor.base) == urpdf::BitmapPriority::prefetch);
        }

        TEST_METHOD(HorizontalPanAndResizeReuseOnlyMatchingGridKeys)
        {
            const auto before = ViewAt(513);
            const auto after = ViewAt(769);
            const auto wider = ViewAt(769, 768);
            const auto changed = ViewAt(769, 768, { 512, 256 });
            int shared = 0;
            for (auto const& request : before.requests)
            {
                if (after.wanted.contains(request.key)) { ++shared; }
                if (request.tile) { Assert::IsFalse(changed.wanted.contains(request.key)); }
            }
            Assert::AreEqual(10, shared); // Base plus three columns of three rows.
            for (auto const& request : after.requests) { Assert::IsTrue(wider.wanted.contains(request.key)); }
        }
    };
}
