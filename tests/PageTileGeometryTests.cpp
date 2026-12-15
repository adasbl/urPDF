#include "CppUnitTest.h"
#include "Core/PageTileGeometry.h"
#include "Core/PageCoordinateMapping.h"
#include "Core/PageLayoutGeometry.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        using namespace urpdf;

        PageRenderPlan Target(PixmapBounds bounds, double scale = 1.0)
        {
            return { PageRenderMode::tiled, RenderScaleBucket(scale), bounds, std::nullopt };
        }

        PageRasterGeometry Preview(int width, int height)
        {
            return { { 0, 0, double(width), double(height) }, {}, { 0, 0, width, height }, { width, height } };
        }

        void CheckRange(PageTileRange range, int firstColumn, int endColumn, int firstRow, int endRow)
        {
            Assert::IsTrue(range.firstColumn == firstColumn && range.endColumn == endColumn);
            Assert::IsTrue(range.firstRow == firstRow && range.endRow == endRow);
        }

        void CheckBounds(PixmapBounds actual, PixmapBounds expected)
        {
            Assert::AreEqual(expected.x0, actual.x0);
            Assert::AreEqual(expected.y0, actual.y0);
            Assert::AreEqual(expected.x1, actual.x1);
            Assert::AreEqual(expected.y1, actual.y1);
        }
    }

    TEST_CLASS(PageTileGeometryTests)
    {
    public:
        TEST_METHOD(HorizontalScrollChangesColumnsAtHalfOpenEdges)
        {
            const auto grid = [](double x)
            {
                return urpdf::PageTileGrid::TryCreate({ x, 513, 512, 512 }, { 0, 0, 2050, 2050 },
                    Preview(1024, 1024), Target({ 0, 0, 2048, 2048 }, 2));
            };
            const auto aligned = grid(513);
            const auto moved = grid(514);
            const auto next = grid(1025);
            Assert::IsTrue(aligned && moved && next);
            CheckRange(aligned->Visible(), 1, 2, 1, 2);
            CheckRange(aligned->Requested(), 0, 3, 0, 3);
            CheckRange(moved->Visible(), 1, 3, 1, 2);
            CheckRange(next->Visible(), 2, 3, 1, 2);
            Assert::IsFalse(aligned->Tile(-1, 0).has_value());
            Assert::IsFalse(aligned->Tile(3, 1).has_value());
            Assert::IsTrue(aligned->Tile(0, 1).has_value());
        }

        TEST_METHOD(ExcludesBordersUniformMarginsAndOffscreenPages)
        {
            // Inner area 800 x 400, image 400 x 400 centered at x = 200.
            const auto grid = [](urpdf::ViewportGeometry view)
            {
                return urpdf::PageTileGrid::TryCreate(view, { 10, 20, 806, 408 }, Preview(400, 400),
                    Target({ 0, 0, 400, 400 }), {}, { 2, 3, 4, 5 });
            };
            for (const auto view : { urpdf::ViewportGeometry{ 0, 0, 212, 500 }, { 612, 50, 80, 80 },
                { 250, 0, 300, 23 }, { 250, 423, 100, 50 }, { 900, 0, 100, 100 } })
            {
                const auto empty = grid(view);
                Assert::IsTrue(empty.has_value());
                CheckRange(empty->Requested(), 0, 0, 0, 0);
                Assert::IsFalse(empty->Tile(0, 0).has_value());
            }
            const auto partial = grid({ 211, 22, 2, 2 });
            Assert::IsTrue(partial && partial->Visible().Contains(0, 0));
            const auto tile = partial->Tile(0, 0).value();
            Assert::AreEqual(200.0, tile.topLeft.x);
            Assert::AreEqual(0.0, tile.topLeft.y);
        }

        TEST_METHOD(FractionalZoomAndRepeaterOffsetsSelectBothSidesOfBookSpread)
        {
            const auto layout = urpdf::CalculatePageLayoutGeometry({ { 1026, 514 }, { 1026, 514 } }, 2, 10, 2400);
            const double zoom = 1.375;
            const urpdf::ViewportGeometry view{ (1100 + 80) * zoom, (1 + 20) * zoom,
                200 * zoom, 512 * zoom, zoom, 80, 20 };
            const auto grid = [&](int index)
            {
                return urpdf::PageTileGrid::TryCreate(view, layout.pageRects[index],
                    Preview(1024, 512), Target({ 0, 0, 1024, 512 }), { { 512, 512 }, 0 });
            };
            const auto left = grid(0);
            const auto right = grid(1);
            Assert::IsTrue(left && right);
            CheckRange(left->Requested(), 1, 2, 0, 1);
            CheckRange(right->Requested(), 0, 1, 0, 1);
        }

        TEST_METHOD(FractionalZoomAtLargeOffsetsKeepsExactEdgesHalfOpen)
        {
            const double zoom = 1.37;
            const auto grid = [&](double delta)
            {
                return urpdf::PageTileGrid::TryCreate({ 0, (100000 + 20 + 513 + delta) * zoom,
                    512 * zoom, 512 * zoom, zoom, 0, 20 }, { 0, 100000, 514, 2050 },
                    Preview(512, 2048), Target({ 0, 0, 512, 2048 }));
            };
            CheckRange(grid(0).value().Visible(), 0, 1, 1, 2);
            CheckRange(grid(1).value().Visible(), 0, 1, 1, 3);
            CheckRange(grid(-1).value().Visible(), 0, 1, 0, 2);
        }

        TEST_METHOD(QuarterTurnsKeepAbsoluteRasterOriginsAndLocalTileIndices)
        {
            const std::array<urpdf::PageRasterTransform, 4> transforms{{
                { 1, 0, 0, 1 }, { 0, 1, -1, 0 }, { -1, 0, 0, -1 }, { 0, -1, 1, 0 } }};
            const std::array<urpdf::PixmapBounds, 4> boxes{{
                { 10, 20, 610, 420 }, { -420, 10, -20, 610 },
                { -610, -420, -10, -20 }, { 20, -610, 420, -10 } }};
            for (std::size_t i = 0; i < boxes.size(); ++i)
            {
                const auto b = boxes[i];
                const urpdf::BitmapSize size{ b.x1 - b.x0, b.y1 - b.y0 };
                const urpdf::PageRasterGeometry displayed{ { 10, 20, 610, 420 }, transforms[i], b, size };
                for (auto border : { urpdf::DefaultPageBorder, urpdf::ElementInsets{}, urpdf::ElementInsets{ 2.5, 3, 4, 0.25 } })
                {
                    constexpr double zoom = 1.375;
                    const auto grid = urpdf::PageTileGrid::TryCreate(
                        { (256 + border.left) * zoom, (128 + border.top) * zoom, 128 * zoom, 128 * zoom, zoom },
                        { 0, 0, size.width + border.left + border.right, size.height + border.top + border.bottom },
                        displayed, Target({ 2*b.x0, 2*b.y0, 2*b.x1, 2*b.y1 }, 2), { { 256, 256 }, 0 }, border);
                    Assert::IsTrue(grid.has_value());
                    CheckRange(grid->Visible(), 2, 3, 1, 2);
                    const auto tile = grid->Tile(2, 1).value();
                    CheckBounds(tile.contentBounds, { 2*b.x0 + 512, 2*b.y0 + 256, 2*b.x0 + 768, 2*b.y0 + 512 });
                    Assert::AreEqual(256.0, tile.topLeft.x);
                    Assert::AreEqual(128.0, tile.topLeft.y);
                }
            }
        }

        TEST_METHOD(RoundedPreviewFringeDoesNotShiftTargetContent)
        {
            const urpdf::PageRasterGeometry preview{ { 0.5, 0.5, 513.5, 513.5 }, {}, { 0, 0, 514, 514 }, { 514, 514 } };
            const auto grid = urpdf::PageTileGrid::TryCreate({ 257.5, 1.5, 256, 256 },
                { 0, 0, 516, 516 }, preview, Target({ 1, 1, 1027, 1027 }, 2));
            Assert::IsTrue(grid.has_value());
            CheckRange(grid->Visible(), 1, 2, 0, 1);
            const auto tile = grid->Tile(1, 0).value();
            Assert::AreEqual(256.5, tile.topLeft.x);
            Assert::AreEqual(0.5, tile.topLeft.y);
        }

        TEST_METHOD(PartialEdgeTilesCoverThePageOnceAndClipOverlap)
        {
            const auto grid = urpdf::PageTileGrid::TryCreate({ 0, 0, 1200, 900 },
                { 0, 0, 951, 651 }, Preview(1100, 700), Target({ 0, 0, 1100, 700 }), { { 512, 512 }, 1, 1 });
            Assert::IsTrue(grid.has_value());
            CheckRange(grid->Visible(), 0, 3, 0, 2);
            CheckRange(grid->Requested(), 0, 3, 0, 2);
            int area = 0;
            for (int y = 0; y < 2; ++y)
            {
                for (int x = 0; x < 3; ++x)
                {
                    const auto tile = grid->Tile(x, y).value();
                    const auto b = tile.contentBounds;
                    area += (b.x1 - b.x0) * (b.y1 - b.y0);
                    if (x > 0) { Assert::AreEqual(grid->Tile(x - 1, y)->bottomRight.x, tile.topLeft.x); }
                    if (y > 0) { Assert::AreEqual(grid->Tile(x, y - 1)->bottomRight.y, tile.topLeft.y); }
                }
            }
            Assert::AreEqual(1100 * 700, area);
            CheckBounds(grid->Tile(0, 0)->renderBounds, { 0, 0, 513, 513 });
            CheckBounds(grid->Tile(2, 1)->contentBounds, { 1024, 512, 1100, 700 });
            CheckBounds(grid->Tile(2, 1)->renderBounds, { 1023, 511, 1100, 700 });
        }

        TEST_METHOD(ComputesOnlyNearbyIndicesForRasterWiderThanInt32)
        {
            constexpr int edge = 2097152000;
            const urpdf::PageRasterGeometry preview{ { -1000, -1000, 1000, 1000 }, {},
                { -1000, -1000, 1000, 1000 }, { 2000, 2000 } };
            const auto grid = urpdf::PageTileGrid::TryCreate({ 1001, 1001, 1.0/4096, 1.0/4096 },
                { 0, 0, 2002, 2002 }, preview, Target({ -edge, -edge, edge, edge }, 2097152));
            Assert::IsTrue(grid.has_value());
            constexpr int index = edge / 512;
            CheckRange(grid->Visible(), index, index + 1, index, index + 1);
            CheckRange(grid->Requested(), index - 1, index + 2, index - 1, index + 2);
            CheckBounds(grid->Tile(index, index)->contentBounds, { 0, 0, 512, 512 });
        }

        TEST_METHOD(RectangularGridSeparatesPrefetchFromOverlapAtExactEdges)
        {
            const auto create = [](urpdf::ViewportGeometry view, int prefetch, int overlap)
            {
                return urpdf::PageTileGrid::TryCreate(view, { 0, 0, 1302, 902 }, Preview(1300, 900),
                    Target({ 0, 0, 1300, 900 }), { { 512, 256 }, prefetch, overlap }).value();
            };
            const auto full = create({ 0, 0, 1302, 902 }, 0, 1);
            CheckRange(full.Visible(), 0, 3, 0, 4);
            CheckBounds(full.Tile(2, 3)->contentBounds, { 1024, 768, 1300, 900 });
            CheckBounds(full.Tile(2, 3)->renderBounds, { 1023, 767, 1300, 900 });
            for (int overlap : { 0, 1 })
            {
                const auto grid = create({ 513, 257, 512, 256 }, 1, overlap);
                CheckRange(grid.Visible(), 1, 2, 1, 2);
                CheckRange(grid.Requested(), 0, 3, 0, 3);
                const auto tile = grid.Tile(1, 1).value();
                CheckBounds(tile.contentBounds, { 512, 256, 1024, 512 });
                CheckBounds(tile.renderBounds, { 512 - overlap, 256 - overlap, 1024 + overlap, 512 + overlap });
                Assert::AreEqual(512.0, tile.topLeft.x);
                Assert::AreEqual(256.0, tile.topLeft.y);
            }
        }

        TEST_METHOD(TileDimensionsFollowRotatedRasterAxes)
        {
            const std::array<urpdf::PageRasterTransform, 4> transforms{{
                { 1, 0, 0, 1 }, { 0, 1, -1, 0 }, { -1, 0, 0, -1 }, { 0, -1, 1, 0 } }};
            const std::array<urpdf::PixmapBounds, 4> boxes{{
                { 0, 0, 1300, 900 }, { -900, 0, 0, 1300 }, { -1300, -900, 0, 0 }, { 0, -1300, 900, 0 } }};
            const std::array<urpdf::TileSize, 5> sizes{{
                { 512, 512 }, { 512, 256 }, { 256, 512 }, { 1024, 512 }, { 511, 257 } }};
            Assert::IsTrue(urpdf::PageTileOptions{}.size == sizes.front());
            for (std::size_t i = 0; i < boxes.size(); ++i)
            {
                const auto b = boxes[i];
                const int w = b.x1 - b.x0, h = b.y1 - b.y0;
                const urpdf::PageRasterGeometry displayed{ { 0, 0, 1300, 900 }, transforms[i], b, { w, h } };
                for (auto size : sizes)
                {
                    const int col = (w - 1) / size.width, row = (h - 1) / size.height;
                    const int x = b.x0 + col * size.width, y = b.y0 + row * size.height;
                    for (int overlap : { 0, 1 })
                    {
                        const auto grid = urpdf::PageTileGrid::TryCreate({ 0, 0, w + 2.0, h + 2.0 },
                            { 0, 0, w + 2.0, h + 2.0 }, displayed, Target(b), { size, 0, overlap }).value();
                        CheckRange(grid.Visible(), 0, col + 1, 0, row + 1);
                        const auto edge = grid.Tile(col, row).value();
                        CheckBounds(edge.contentBounds, { x, y, b.x1, b.y1 });
                        CheckBounds(edge.renderBounds, { col ? x - overlap : x, row ? y - overlap : y, b.x1, b.y1 });
                    }
                }
            }
        }

        TEST_METHOD(UnpaddedEdgeUsesExactClipAndRejectsOverflowingPadding)
        {
            using namespace urpdf;
            PageTileGeometry tile{ { 0, 0, 49, 49 }, { 0, 0, 49, 49 }, {}, { 1, 1 } };
            const auto placement = PlaceTile(tile, tile.renderBounds).value();
            Assert::AreEqual(placement.image.width, placement.clip.width);
            Assert::AreEqual(placement.image.height, placement.clip.height);
            tile.renderBounds.x1 = 51;
            tile.bottomRight.x = (std::numeric_limits<double>::max)();
            Assert::IsFalse(PlaceTile(tile, tile.renderBounds).has_value());
        }

        TEST_METHOD(RejectsTranslatedPreviewMatrices)
        {
            for (double x : { 0.0, 1.0 })
            {
                auto preview = Preview(100, 100);
                preview.transform.e = x;
                preview.transform.f = 1 - x;
                Assert::IsFalse(urpdf::PageTileGrid::TryCreate({ 0, 0, 100, 100 },
                    { 0, 0, 102, 102 }, preview, Target({ 0, 0, 100, 100 })).has_value());
            }
        }

        TEST_METHOD(PlacementClipsPaddingWithoutStretchingContent)
        {
            const urpdf::PageTileGeometry tile{ { -512, -256, 0, 0 }, { -513, -257, 1, 0 },
                { 8.25, 16.5 }, { 136.25, 80.5 } };
            const auto placement = urpdf::PlaceTile(tile, tile.renderBounds).value();
            Assert::AreEqual(8.0, placement.image.x);
            Assert::AreEqual(16.25, placement.image.y);
            Assert::AreEqual(128.5, placement.image.width);
            Assert::AreEqual(64.25, placement.image.height);
            Assert::AreEqual(0.25, placement.clip.x);
            Assert::AreEqual(0.25, placement.clip.y);
            Assert::AreEqual(128.0, placement.clip.width);
            Assert::AreEqual(64.0, placement.clip.height);
            Assert::IsFalse(urpdf::PlaceTile(tile, { -512, -257, 2, 0 }).has_value());
        }

        TEST_METHOD(PlacementMatchesOverlayAtFractionalZoomAndRoundedPreviewEdges)
        {
            const urpdf::PageRasterGeometry preview{ { 0.5, 0.5, 513.5, 513.5 }, {},
                { 0, 0, 514, 514 }, { 514, 514 } };
            for (double width : { 670.25, 581.5 })
            {
                const auto mapping = urpdf::PageCoordinateMapping::TryCreate(preview, { width, 487.5 }).value();
                const auto anchor = mapping.PdfToElementPoint({ 256.5, 128.5 }).value();
                for (int extra : { 0, 1 })
                {
                    const auto grid = urpdf::PageTileGrid::TryCreate({ 0, 0, 1200, 900, 1.375 },
                        { 0, 0, width + 2, 489.5 }, preview, Target({ 1, 1, 1027, 1027 }, 2),
                        { { 512, 256 }, 0, extra }).value();
                    const auto tile = grid.Tile(1, 1).value();
                    const auto placement = urpdf::PlaceTile(tile, tile.renderBounds).value();
                    Assert::AreEqual(anchor.x, placement.image.x + placement.clip.x, 1e-9);
                    Assert::AreEqual(anchor.y, placement.image.y + placement.clip.y, 1e-9);
                    Assert::AreEqual(grid.Tile(2, 1)->topLeft.x, anchor.x + placement.clip.width, 1e-9);
                    Assert::AreEqual(grid.Tile(1, 2)->topLeft.y, anchor.y + placement.clip.height, 1e-9);
                }
            }
        }

        TEST_METHOD(DiagonalPanPreservesSharedPhysicalEdgesAcrossDpiAndZoom)
        {
            using namespace urpdf;
            const auto preview = Preview(2048, 2048);
            for (double dpi : { 1.0, 1.25, 1.5, 2.0 })
            {
                for (double zoom : { 1.25, 1.375, 10.0 })
                {
                    const auto bucket = RenderScaleBucket(PageRenderScale(2048, 2048, 0, 4098, 4098, zoom, dpi));
                    const double scale = RenderScaleForBucket(bucket);
                    const int side = static_cast<int>(std::ceil(2048 * scale));
                    const auto plan = Target({ 0, 0, side, side }, scale);
                    for (int step = 0; step <= 16; ++step)
                    {
                        const auto offset = (4098 * zoom - 720) * step / 16;
                        const auto grid = PageTileGrid::TryCreate({ offset, offset, 720, 720, zoom },
                            { 0, 0, 4098, 4098 }, preview, plan).value();
                        const auto range = grid.Visible();
                        Assert::IsTrue(range.endColumn > range.firstColumn && range.endRow > range.firstRow);
                        const auto project = [&](double dip) { return ((dip + 1) * zoom - offset) * dpi; };
                        for (auto col = range.firstColumn; col < range.endColumn; ++col)
                        {
                            const auto tile = grid.Tile(col, col).value();
                            const auto rect = PlaceTile(tile, tile.renderBounds).value().image;
                            const auto expected = project(2.0 * tile.contentBounds.x0 / scale);
                            Assert::AreEqual(expected, project(rect.x), 1e-8);
                            Assert::AreEqual(expected, project(rect.y), 1e-8);
                            if (col + 1 < range.endColumn)
                            {
                                const auto next = grid.Tile(col + 1, col + 1).value();
                                Assert::AreEqual(project(next.topLeft.x), project(rect.x + rect.width), 1e-8);
                                Assert::AreEqual(project(next.topLeft.y), project(rect.y + rect.height), 1e-8);
                            }
                        }
                    }
                }
            }
        }

        TEST_METHOD(RejectsInvalidInputsBeforeIndexArithmetic)
        {
            const auto grid = [](urpdf::PageTileOptions options, double zoom = 1.0)
            {
                return urpdf::PageTileGrid::TryCreate({ 0, 0, 100, 100, zoom },
                    { 0, 0, 102, 102 }, Preview(100, 100), Target({ 0, 0, 100, 100 }), options);
            };
            Assert::IsFalse(grid({ { 0, 512 } }).has_value());
            Assert::IsFalse(grid({ { 512, 0 } }).has_value());
            Assert::IsFalse(grid({ { -1, 512 }, 1, 1 }).has_value());
            Assert::IsFalse(grid({ { 512, -1 }, 1, 1 }).has_value());
            Assert::IsTrue(grid({ { 8192, 2048 } }).has_value());
            Assert::IsFalse(grid({ { 8192, 2049 } }).has_value());
            Assert::IsFalse(grid({ { 8191, 1 }, 1, 1 }).has_value());
            Assert::IsFalse(grid({ { 1, 8191 }, 1, 1 }).has_value());
            Assert::IsFalse(grid({ { 1, 1 }, 0, (std::numeric_limits<int>::max)() }).has_value());
            Assert::IsFalse(grid({ { 512, 512 }, -1 }).has_value());
            Assert::IsFalse(grid({ { 512, 512 }, 1, -1 }).has_value());
            Assert::IsFalse(grid({ { 4096, 4096 }, 1, 1 }).has_value());
            Assert::IsFalse(grid({}, 0).has_value());
            Assert::IsFalse(grid({}, std::numeric_limits<double>::quiet_NaN()).has_value());
        }
    };
}
