#include "CppUnitTest.h"
#include "Core/PageRenderQueue.h"
#include "Core/RenderDiagnostics.h"
#include "Core/TileBufferSlot.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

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
        TEST_METHOD(DisabledDiagnosticsKeepCountersAndRejectLateTiming)
        {
            using namespace urpdf;
            RenderDiagnostics diagnostics;
            DocumentRenderMetrics doc;
            const auto key = ViewAt(513).requests.at(1).key;
            PageRenderMetrics result;
            result.pixelCount = 100;
            result.recordedList = true;
            result.status = PageRenderOutcome::applied;
            const auto begin = [&]
            {
                diagnostics.Begin(doc, 1, 2, 0, { 0, 0, 100, 100 }, 1, 1, {}, {});
                diagnostics.Submit(key, doc.viewTiming.sequence, 40, 1, key.renderScaleBucket);
            };
            begin();
            diagnostics.Sample(doc, { 1, 0, 1, 0 }, TilePresentation::partial, {});
            Assert::IsTrue(!diagnostics.previous && !doc.viewTiming.sequence && !doc.coverage.pages);
            Assert::IsFalse(diagnostics.Finish(doc, key, result));
            Assert::IsTrue(doc.partialSwaps == 1 && doc.tilesRendered == 1 && doc.listsRecorded == 1);
            diagnostics.Enable(true);
            begin();
            diagnostics.Enable(false);
            diagnostics.Enable(true);
            Assert::IsFalse(diagnostics.Finish(doc, key, result));
            Assert::IsTrue(!doc.lastRenderAttempt && doc.appliedRenderCount == 2);
            begin();
            Assert::IsTrue(diagnostics.Finish(doc, key, result));
            Assert::AreEqual(60.0, doc.outsideTilePixels);
        }

        TEST_METHOD(SharedDiagnosticsUseSubmissionScaleAndVisibleCoverage)
        {
            using namespace urpdf;
            using namespace std::chrono_literals;
            RenderDiagnostics diagnostics;
            diagnostics.Enable(true);
            DocumentRenderMetrics doc;
            const auto start = ViewTiming::Clock::time_point{};
            const auto target = RenderScaleBucket(3);
            const auto begin = [&](double zoom)
            {
                diagnostics.Begin(doc, 1, 2, 90, { 0, 0, 700, 500, zoom }, 1.5, 0.5,
                    { { 512, 256 }, 1, 1 }, start);
            };
            begin(4);
            diagnostics.Sample(doc, { 1, 0, 2, 2 }, TilePresentation::waiting, start + 5ms);
            diagnostics.Sample(doc, { 1, 0, 2, 1 }, TilePresentation::waiting, start + 12ms);
            Assert::IsFalse(doc.viewTiming.completeMs.has_value());
            diagnostics.Sample(doc, { 1, 0, 2, 0 }, TilePresentation::complete, start + 24ms);
            Assert::AreEqual(12.0, doc.viewTiming.firstTileMs.value());
            Assert::AreEqual(24.0, doc.viewTiming.completeMs.value());
            for (auto kind : { PageBitmapKind::fullPage, PageBitmapKind::preview, PageBitmapKind::tile })
            {
                begin(4);
                const PageBitmapCacheKey key{ 1, 0, 90, kind == PageBitmapKind::preview ? RenderScaleBucket(1) : target, kind };
                diagnostics.Submit(key, doc.viewTiming.sequence, 75, 2.98, target);
                begin(6);
                PageRenderMetrics result;
                result.queueMs = 3;
                result.renderMs = 5;
                result.copyMs = 2;
                result.pixelCount = 100;
                Assert::IsTrue(diagnostics.Finish(doc, key, result));
                const auto& m = doc.lastRenderAttempt.value();
                Assert::IsTrue(m.kind == kind && m.generation == 2 && m.view + 1 == doc.viewTiming.sequence);
                Assert::IsTrue(m.queueMs == 3 && m.renderMs == 5 && m.copyMs == 2);
                Assert::IsTrue(m.viewportWidth == 700 && m.viewportHeight == 500 && m.dpi == 144 && m.effectiveZoom == 2);
                Assert::IsTrue(m.tileSize == TileSize{ 512, 256 } && m.overlap == 1 && m.prefetch == 1);
                Assert::IsTrue(m.requestedScale == 2.98 && m.canonicalScale == 3);
                Assert::AreEqual(kind == PageBitmapKind::preview ? 1.0 : 3.0, m.renderScale);
                Assert::AreEqual(kind == PageBitmapKind::tile ? 25.0 : 0.0, m.outsidePixels);
            }
            Assert::AreEqual(15.0, doc.totalRenderMs);
        }

        TEST_METHOD(ActualBorderAlignsViewProtectionAndVisibleTileCoverage)
        {
            using namespace urpdf;
            for (auto border : { ElementInsets{}, ElementInsets{ 4.5, 2.25, 1, 0.5 } })
            {
                auto page = TargetPage();
                page.border = border;
                page.rect = { 17, 31, 4096 + border.left + border.right, 4096 + border.top + border.bottom };
                constexpr double zoom = 1.375;
                const ViewportGeometry viewport{ (17 + border.left + 512) * zoom,
                    (31 + border.top + 256) * zoom, 256 * zoom, 256 * zoom, zoom };
                PageRenderView view;
                view.AddPage(viewport, page, &PreviewGeometry);
                view.Prioritize();
                const auto local = page.LocalViewport(ToLayoutViewport(viewport).value());
                Assert::AreEqual(512.0, local.left);
                Assert::AreEqual(256.0, local.top);
                Assert::AreEqual(0.0, view.requests.at(1).distance);
                Assert::AreEqual(512.0 * 512, VisibleTilePixels(view.requests.at(1).tile.value(), local));
                Assert::IsTrue(view.requests.at(2).priority == BitmapPriority::prefetch);
            }
        }

        TEST_METHOD(InvalidLayoutAndCoverageCannotProduceNonfiniteMeasurements)
        {
            using namespace urpdf;
            constexpr auto tiny = std::numeric_limits<double>::denorm_min();
            constexpr auto huge = (std::numeric_limits<double>::max)();
            constexpr auto inf = std::numeric_limits<double>::infinity();
            Assert::IsFalse(ToLayoutViewport({ 0, 0, 1, 1, tiny }).has_value());
            Assert::IsFalse(ToLayoutViewport({ 0, 0, tiny, 1, huge }).has_value());
            Assert::IsFalse(ToLayoutViewport({ huge, 0, huge, 1 }).has_value());
            ViewTiming timing;
            timing.Sample({ 1, 0, 1, 0 }, ViewTiming::Clock::now());
            Assert::IsFalse(timing.completeMs || timing.firstTileMs);
            PageTileGeometry tile{ { INT32_MIN, 0, INT32_MAX, 1 }, {}, {}, { 1, 1 } };
            Assert::AreEqual(4294967295.0, VisibleTilePixels(tile, { 0, 0, 1, 1 }));
            Assert::AreEqual(0.0, VisibleTilePixels(tile, { 0, 0, inf, 1 }));
            tile.contentBounds.y1 = -1;
            Assert::AreEqual(0.0, VisibleTilePixels(tile, { 0, 0, 1, 1 }));
            const TileSize previous{ 256, 1024 };
            Assert::IsTrue(CompareTileSizes(inf, 256, previous) == previous);
            Assert::IsTrue(CompareTileSizes(tiny, 256, previous) == previous);
        }

        TEST_METHOD(InvalidScaleResetsPendingSwap)
        {
            using namespace urpdf;
            const auto view = ViewAt(513);
            TileSwap swap;
            const auto evaluate = [&](double zoom, double dpi)
            {
                const auto missing = [](auto const&) { return false; };
                return swap.Evaluate({ 1, 1, 0, zoom, dpi }, view.wanted, TileSwap::Clock::now(), missing, missing);
            };
            for (double invalid : { 0.0, -1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() })
            {
                Assert::IsTrue(evaluate(1, 1) == TilePresentation::progressive);
                Assert::IsTrue(evaluate(2, 1) == TilePresentation::waiting);
                Assert::IsTrue(evaluate(invalid, 1) == TilePresentation::progressive);
                Assert::IsFalse(swap.Waiting());
                Assert::IsTrue(evaluate(1, invalid) == TilePresentation::progressive);
            }
        }

        TEST_METHOD(CoverageNeedsEveryAttachedBaseAndVisibleTileButNoPrefetch)
        {
            using namespace urpdf;
            using namespace std::chrono_literals;
            ViewTiming timing;
            const auto start = ViewTiming::Clock::time_point{};
            timing.Begin(start);
            RenderCoverage c;
            timing.Sample(c, start);
            Assert::IsFalse(timing.completeMs.has_value());
            c.pages = 2;
            c.missingPages = 1;
            c.Observe(true, 64);
            c.Observe(false, 128);
            timing.Sample(c, start + 35ms);
            Assert::AreEqual(35.0, timing.firstTileMs.value());
            Assert::AreEqual(128.0, c.missingPixels);
            c.missingPages = 0;
            timing.Sample(c, start + 40ms);
            Assert::IsFalse(timing.completeMs.has_value());
            timing.Begin(start + 50ms);
            Assert::AreEqual(1u, timing.interrupted);
            Assert::IsFalse(timing.firstTileMs.has_value());
            timing.Sample({ 2, 0, 3, 0 }, start + 100ms);
            timing.Sample({ 2, 0, 3, 0 }, start + 130ms);
            Assert::AreEqual(50.0, timing.completeMs.value());
            timing.Begin(start + 140ms);
            timing.Sample({ 1, 0 }, start + 141ms);
            Assert::AreEqual(1.0, timing.completeMs.value());
            Assert::IsFalse(timing.firstTileMs.has_value());
            Assert::AreEqual(1u, timing.interrupted);
        }

        TEST_METHOD(VisiblePixelsExcludeClippedMarginsAndOverlap)
        {
            using namespace urpdf;
            PageTileGeometry tile{ { -512, 0, 0, 256 }, { -513, -1, 1, 257 }, { 10, 20 }, { 266, 148 } };
            Assert::AreEqual(512.0 * 256, VisibleTilePixels(tile, { 0, 0, 300, 300 }));
            Assert::AreEqual(256.0 * 128, VisibleTilePixels(tile, { 138, 84, 300, 300 }));
            Assert::AreEqual(0.0, VisibleTilePixels(tile, { 266, 20, 300, 300 }));
        }

        TEST_METHOD(AdaptiveExperimentUsesOnlyCandidateGridsAndKeepsTies)
        {
            using namespace urpdf;
            const TileSize square{ 512, 512 };
            Assert::IsTrue(CompareTileSizes(4096, 1024, square) == TileSize{ 1024, 256 });
            Assert::IsTrue(CompareTileSizes(1024, 4096, square) == TileSize{ 256, 1024 });
            Assert::IsTrue(CompareTileSizes(2048, 2048, square) == square);
            Assert::IsTrue(CompareTileSizes(0, 0, square) == square);
            Assert::IsTrue(CompareTileSizes(1536, 1536, square) == square);
        }

        TEST_METHOD(SwapsAllVisibleTilesTogetherWithoutWaitingForTheMargin)
        {
            using namespace urpdf;
            using enum TilePresentation;
            TileSwap swap;
            TileViewScale scale{ 1, 1, 0, 1, 1 };
            const auto page = TargetPage();
            PageRenderView view;
            view.AddPage({ 513, 513, 1024, 768 }, page, &PreviewGeometry);
            Assert::IsTrue(view.wanted.size() == 31); // 12 visible, 18 prefetched, one preview.
            BitmapLru<int> cache;
            cache.Store(page.base, 1, 4);
            auto evaluate = [&]
            {
                return swap.Evaluate(scale, view.wanted, {}, [&](auto key) { return cache.Contains(key); },
                    [](auto const&) { return false; });
            };
            Assert::IsTrue(evaluate() == progressive);
            scale.zoom = 2;
            int missing = 12;
            for (auto it = view.requests.rbegin(); it != view.requests.rend(); ++it)
            {
                if (it->priority != BitmapPriority::visibleTile) { continue; }
                Assert::IsTrue(evaluate() == waiting);
                cache.Store(it->key, 1, 4);
                --missing;
            }
            Assert::AreEqual(0, missing);
            Assert::IsTrue(evaluate() == complete);
            Assert::IsTrue(evaluate() == progressive);
            scale.dpi = 1.5;
            Assert::IsTrue(evaluate() == complete); // All cache hits.
        }

        TEST_METHOD(ScrollChangesTheRequiredSetWithoutExtendingTheDeadline)
        {
            using namespace urpdf;
            using namespace std::chrono_literals;
            using enum TilePresentation;
            TileSwap swap(250ms);
            auto view = ViewAt(513, 256);
            const auto first = view.requests[1].key;
            const auto start = TileSwap::Clock::time_point{};
            const auto evaluate = [&](double zoom, auto elapsed)
            {
                return swap.Evaluate({ 1, 1, 0, zoom, 1 }, view.wanted, start + elapsed,
                    [](auto const& key) { return key.kind == PageBitmapKind::preview; },
                    [](auto const&) { return false; });
            };
            Assert::IsTrue(evaluate(1, 0ms) == progressive);
            Assert::IsTrue(evaluate(2, 10ms) == waiting);
            view = ViewAt(769, 256);
            Assert::IsTrue(view.wanted.at(first) == BitmapPriority::prefetch);
            Assert::IsTrue(evaluate(2, 245ms) == waiting);
            Assert::IsTrue(swap.Deadline() == start + 260ms);
            Assert::IsTrue(evaluate(2, 260ms) == partial);
            Assert::IsTrue(evaluate(2, 261ms) == progressive);
            Assert::IsTrue(evaluate(3, 300ms) == waiting);
            Assert::IsTrue(evaluate(4, 490ms) == waiting);
            Assert::IsTrue(swap.Deadline() == start + 740ms);
            swap.Reset();
            Assert::IsTrue(evaluate(4, 520ms) == progressive);
        }

        TEST_METHOD(BookViewWaitsForBothPagesAndFallsBackOnlyOnVisibleFailure)
        {
            using namespace urpdf;
            using enum TilePresentation;
            TileSwap swap;
            PageRenderView view;
            for (int page : { 0, 1 }) { view.AddPage({ 513, 513, 256, 256 }, TargetPage(page), &PreviewGeometry); }
            const auto evaluate = [&](TileViewScale scale, bool failVisible)
            {
                return swap.Evaluate(scale, view.wanted, {},
                    [](auto const& key) { return key.pageIndex == 0 || key.kind == PageBitmapKind::preview; },
                    [&](auto const& key) { return failVisible || view.wanted.at(key) == BitmapPriority::prefetch; });
            };
            Assert::IsTrue(evaluate({ 1, 1, 0, 1, 1 }, false) == progressive);
            Assert::IsTrue(evaluate({ 1, 1, 0, 1, 1.5 }, false) == waiting);
            Assert::IsTrue(evaluate({ 1, 1, 0, 1, 1.5 }, true) == partial);
            Assert::IsTrue(evaluate({ 1, 1, 0, 1, 1.5 }, false) == progressive);
            Assert::IsTrue(evaluate({ 1, 1, 0, 2, 1.5 }, false) == waiting);
            Assert::IsTrue(evaluate({ 1, 2, 90, 2, 1.5 }, false) == progressive);
            Assert::IsTrue(evaluate({ 1, 2, 90, 3, 1.5 }, false) == waiting);
            Assert::IsTrue(evaluate({ 2, 1, 0, 3, 1.5 }, false) == progressive);
        }

        TEST_METHOD(WaitsForTheReplacementPreviewAndItsVisibleGridInOneSwap)
        {
            using namespace urpdf;
            using enum TilePresentation;
            TileSwap swap;
            TileViewScale scale{ 1, 1, 0, 1, 1 };
            const auto page = TargetPage();
            PageRenderView view;
            BitmapLru<int> cache;
            auto evaluate = [&]
            {
                return swap.Evaluate(scale, view.wanted, {}, [&](auto key) { return cache.Contains(key); },
                    [](auto const&) { return false; });
            };
            Assert::IsTrue(evaluate() == progressive);
            scale.zoom = 1.25;
            view.AddPage({ 513, 513, 256, 256 }, page, nullptr);
            Assert::IsTrue(evaluate() == waiting);
            cache.Store(page.base, 1, 4);
            view = ViewAt(513, 256);
            Assert::IsTrue(evaluate() == waiting);
            const auto next = ViewAt(769, 256);
            const auto promoted = next.requests[1].key;
            Assert::IsTrue(view.wanted.at(promoted) == BitmapPriority::prefetch);
            cache.Store(promoted, 1, 4);
            Assert::IsTrue(evaluate() == waiting);
            view = next;
            Assert::IsTrue(evaluate() == complete);
        }

        TEST_METHOD(TimeoutAndRejectedPreviewReleaseOnlyTheReplacingBase)
        {
            using namespace urpdf;
            using namespace std::chrono_literals;
            using enum TilePresentation;
            const auto page = TargetPage();
            const auto neighbor = TargetPage(1).base;
            auto old = page.base;
            old.kind = PageBitmapKind::fullPage;
            const BitmapView wanted{ { page.base, BitmapPriority::preview } };
            for (const bool timeout : { false, true })
            {
                BitmapLru<int> cache(20);
                PageRenderQueue queue;
                TileSwap swap;
                TileViewScale scale{ 1, 1, 0, 1, 1 };
                auto evaluate = [&](auto elapsed)
                {
                    return swap.Evaluate(scale, wanted, TileSwap::Clock::time_point{} + elapsed,
                        [&](auto key) { return cache.Contains(key); },
                        [&](auto key) { return queue.Blocked(key); });
                };
                cache.SetView({ { old, BitmapPriority::retainedBitmap }, { neighbor, BitmapPriority::retainedBitmap },
                    { page.base, BitmapPriority::preview } });
                Assert::IsTrue(cache.Store(old, 1, 12) && cache.Store(neighbor, 2, 8));
                queue.Update(wanted, 1, 20);
                Assert::IsTrue(evaluate(0ms) == progressive);
                scale.zoom = 2;
                Assert::IsTrue(evaluate(10ms) == waiting);
                if (!timeout)
                {
                    const auto ticket = queue.Start(page.base);
                    Assert::IsFalse(cache.Store(page.base, 3, 6));
                    queue.Finish(ticket, RenderCompletion::rejected);
                }
                Assert::IsTrue(evaluate(timeout ? 260ms : 11ms) == partial);
                Assert::IsTrue(cache.Contains(old) && cache.Contains(neighbor));
                queue.RetryAfterSwap();
                cache.SetView({ { old, BitmapPriority::displayedBase }, { neighbor, BitmapPriority::displayedBase },
                    { page.base, BitmapPriority::preview } });
                const auto retry = queue.Start(page.base);
                Assert::IsTrue(retry && cache.Store(page.base, 3, 6));
                queue.Finish(retry, RenderCompletion::applied);
                Assert::IsFalse(queue.Busy());
                Assert::IsTrue(cache.Contains(neighbor) && cache.Contains(page.base) && !cache.Contains(old));
            }
        }

        TEST_METHOD(ReleasingPreviousImagesRetriesMemoryPressureButNotRenderFailures)
        {
            using namespace urpdf;
            PageRenderQueue queue;
            const auto view = ViewAt(513);
            queue.Update(view.wanted, 1, 100);
            const auto failed = view.requests[1].key;
            const auto blocked = view.requests[2].key;
            queue.Finish(queue.Start(failed), RenderCompletion::failed);
            queue.Finish(queue.Start(blocked), RenderCompletion::noSpace);
            Assert::IsTrue(queue.Blocked(failed) && queue.Blocked(blocked));
            queue.RetryAfterSwap();
            Assert::IsTrue(queue.Blocked(failed));
            Assert::IsTrue(queue.Start(blocked) != nullptr);
        }

        TEST_METHOD(DpiRefreshRestoresClampedOffsetsOnlyAtTheSameLogicalSizeAndZoom)
        {
            const urpdf::ViewportGeometry before{ 125, 480, 1344, 725, 1.5 };
            auto after = before;
            after.width += 0.75;
            after.height -= 1;
            after.scrollableWidth = 160;
            after.scrollableHeight = 450;
            after.offsetX = 0;
            after.offsetY = 350;
            const auto restored = urpdf::RestoreDpiOffsets(before, after).value();
            Assert::AreEqual(125.0, restored.x);
            Assert::AreEqual(450.0, restored.y);
            after.width = 1600;
            Assert::AreEqual(0.0, urpdf::RestoreDpiOffsets(before, after)->x);
            after.height = 950;
            Assert::IsFalse(urpdf::RestoreDpiOffsets(before, after).has_value());
            after = before;
            after.scrollableWidth = 160;
            Assert::IsFalse(urpdf::RestoreDpiOffsets(before, after).has_value());
            after.offsetX = 0;
            after.zoom = 2;
            Assert::IsFalse(urpdf::RestoreDpiOffsets(before, after).has_value());
        }

        TEST_METHOD(DpiTransitionSkipsTransientLayoutsAndStartsSwapAtTheStableView)
        {
            using namespace urpdf;
            using namespace std::chrono_literals;
            DpiRefresh dpi;
            TileSwap swap;
            const auto view = ViewAt(513, 256);
            const auto start = TileSwap::Clock::time_point{};
            const auto present = [&](double scale, auto elapsed)
            {
                return swap.Evaluate({ 1, 1, 0, 4, scale }, view.wanted, start + elapsed,
                    [](auto const&) { return false; }, [](auto const&) { return false; });
            };
            ViewportGeometry stable{ 1474, 5866.38, 1422.67, 692.667, 4, 0, 0, 2948, 11733 };
            Assert::IsTrue(dpi.Accept(stable));
            Assert::IsTrue(present(1.5, 0ms) == TilePresentation::progressive);
            dpi.Begin();
            Assert::IsFalse(dpi.Accept({ 0, 0, 2136, 1084, 4 }));
            stable.width = 1422;
            stable.height = 692;
            Assert::IsFalse(dpi.Settle(stable).has_value());
            Assert::IsTrue(dpi.Accept(stable));
            Assert::IsTrue(present(1, 200ms) == TilePresentation::waiting);
            dpi.Begin();
            Assert::IsFalse(dpi.Accept({ 0, 0, 946.667, 431.333, 4 }));
            stable.height = 693.333;
            Assert::IsFalse(dpi.Settle(stable).has_value());
            Assert::IsTrue(dpi.Accept(stable));
            Assert::IsTrue(present(1.5, 420ms) == TilePresentation::waiting);
            Assert::IsTrue(swap.Deadline() == start + 670ms);
        }

        TEST_METHOD(DpiRestoreWaitsForBothOffsetsAndFallsBackWithoutAnEvent)
        {
            using namespace urpdf;
            DpiRefresh dpi;
            const ViewportGeometry before{ 125, 480, 1344, 725, 1.5, 0, 0, 160, 500 };
            auto clamped = before;
            clamped.offsetX = clamped.offsetY = 0;
            dpi.Accept(before);
            dpi.Begin();
            Assert::IsTrue(dpi.Settle(clamped).has_value());
            Assert::IsFalse(dpi.Accept(clamped));
            auto partial = before;
            partial.offsetX = 0;
            Assert::IsFalse(dpi.Accept(partial));
            partial.offsetX = 124.75;
            Assert::IsTrue(dpi.Accept(partial));
            Assert::IsFalse(dpi.Pending());

            dpi.Begin();
            Assert::IsTrue(dpi.Settle(clamped).has_value());
            Assert::IsFalse(dpi.Settle(clamped).has_value());
            Assert::IsTrue(dpi.Accept(clamped));
        }

        TEST_METHOD(DpiRestorePreservesTheOriginalPositionUnlessNavigationSupersedesIt)
        {
            using namespace urpdf;
            DpiRefresh dpi;
            ViewportGeometry view{ 125, 480, 1344, 725, 1.5, 0, 0, 160, 500 };
            dpi.Accept(view);
            dpi.Begin();
            view.offsetX = 0;
            Assert::IsTrue(dpi.Settle(view).has_value());
            dpi.Begin();
            Assert::AreEqual(125.0, dpi.Settle(view)->x);
            dpi.ForgetPosition();
            Assert::IsFalse(dpi.Settle(view).has_value());
            Assert::IsTrue(dpi.Accept(view));
            dpi.Begin();
            view.offsetY = 100;
            dpi.ForgetPosition();
            Assert::IsFalse(dpi.Settle(view).has_value());
            Assert::IsTrue(dpi.Accept(view));
        }

        TEST_METHOD(DpiRestoreRejectsInvalidScrollRanges)
        {
            const urpdf::ViewportGeometry before{ 125, 480, 1344, 725, 1.5, 0, 0, 160, 500 };
            for (double limit : { -1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() })
            {
                auto after = before;
                after.offsetX = after.offsetY = 0;
                after.scrollableWidth = limit;
                Assert::IsFalse(urpdf::RestoreDpiOffsets(before, after).has_value());
                after.scrollableWidth = 160;
                after.scrollableHeight = limit;
                Assert::IsFalse(urpdf::RestoreDpiOffsets(before, after).has_value());
            }
        }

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
            Assert::IsTrue(view.requests.back().key == neighbor.base);
            double distance = 0;
            for (size_t i = 3; i + 1 < view.requests.size(); ++i)
            {
                auto const& request = view.requests[i];
                Assert::IsTrue(request.tile && request.priority == urpdf::BitmapPriority::prefetch);
                Assert::IsTrue(request.distance >= distance);
                distance = request.distance;
            }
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

        TEST_METHOD(RechecksScaleAndRotationEvenWhenPreviewIsUnchanged)
        {
            auto page = TargetPage();
            const auto key = ViewAt(513).requests[1].key;
            Assert::IsTrue(page.Matches(key));
            ++page.plan.targetBucket;
            Assert::IsTrue(page.Matches(TargetPage().base));
            Assert::IsFalse(page.Matches(key));
            page = TargetPage();
            page.base.rotation = 90;
            Assert::IsFalse(page.Matches(key));
            Assert::IsFalse(page.Matches(TargetPage().base));
            page = TargetPage();
            page.options.size.height = 256;
            Assert::IsFalse(page.Matches(key));
        }

        TEST_METHOD(PreviewFromCacheOrCompletionUnlocksTheSameTiles)
        {
            for (bool cached : { false, true })
            {
                urpdf::BitmapLru<int> cache;
                urpdf::PageRenderQueue queue;
                urpdf::PageRenderQueue::Ticket pending;
                const auto page = TargetPage();
                if (cached) { cache.Store(page.base, 1, 4); }
                const auto pump = [&]
                {
                    urpdf::PageRenderView view;
                    view.AddPage({ 513, 513, 768, 256 }, page, cache.Get(page.base) ? &PreviewGeometry : nullptr);
                    view.Prioritize();
                    cache.SetView(view.wanted);
                    queue.Update(view.wanted, 1, cache.GetMetrics().bytes);
                    queue.Dispatch(view, [&](auto const& r) { return cache.Contains(r.key); },
                        [&](auto job, auto const&) { pending = job; return urpdf::DispatchResult::queued; });
                };
                pump();
                if (!cached)
                {
                    Assert::IsTrue(pending && pending->key == page.base);
                    cache.Store(page.base, 1, 4);
                    queue.Finish(pending, urpdf::RenderCompletion::applied);
                    pump();
                }
                Assert::IsTrue(pending && pending->key.kind == urpdf::PageBitmapKind::tile);
                Assert::IsTrue(pending->key.column == 3 && pending->key.row == 2);
                const auto first = pending;
                pump();
                Assert::IsTrue(first == pending);
                cache.Store(first->key, 2, 4);
                queue.Finish(first, urpdf::RenderCompletion::applied);
                queue.Detach();
                pump();
                Assert::IsTrue(pending->key != first->key && pending->key != page.base);
            }
        }

        TEST_METHOD(SharedTileSurvivesPanButGridGenerationAndTabChangesCancelIt)
        {
            urpdf::PageRenderQueue queue;
            const auto view = ViewAt(513);
            const auto key = view.requests[1].key;
            queue.Update(view.wanted, 1, 0);
            auto first = queue.Start(key);
            queue.Update(ViewAt(769).wanted, 1, 0);
            Assert::IsTrue(queue.Current(first));
            queue.Update(ViewAt(769, 512, { 512, 256 }).wanted, 1, 0);
            Assert::IsTrue(first->cancelled->load());
            queue.Finish(first, urpdf::RenderCompletion::cancelled);
            queue.Update(view.wanted, 1, 0);
            auto next = queue.Start(key);
            queue.Update(view.wanted, 2, 0);
            Assert::IsFalse(queue.Current(next));
            queue.Finish(next, urpdf::RenderCompletion::stale);
            auto oldTab = queue.Start(key);
            queue.Detach();
            queue.Update(view.wanted, 2, 0);
            Assert::IsFalse(queue.Current(oldTab));
            queue.Finish(oldTab, urpdf::RenderCompletion::cancelled);
            auto current = queue.Start(key);
            queue.Finish(oldTab, urpdf::RenderCompletion::failed);
            Assert::IsTrue(queue.Current(current));
            current.reset(); // Dropped dispatcher callback.
            Assert::IsFalse(queue.Busy());
        }

        TEST_METHOD(FailedTileSurvivesPanAndMemoryRecoveryUntilItLeavesTheRing)
        {
            using namespace urpdf;
            const auto view = ViewAt(513, 256);
            const auto tile = view.requests[1].key;
            const auto moved = ViewAt(769, 256);
            Assert::IsTrue(moved.wanted.at(tile) == BitmapPriority::prefetch);
            PageRenderQueue queue;
            queue.Update(view.wanted, 1, 100);
            queue.Finish(queue.Start(tile), RenderCompletion::failed);
            queue.Update(moved.wanted, 1, 100);
            Assert::IsTrue(queue.Start(tile) == nullptr);
            queue.Update(view.wanted, 1, 90);
            queue.RetryAfterSwap();
            Assert::IsTrue(queue.Blocked(tile));

            const auto away = ViewAt(1537, 256);
            Assert::IsFalse(away.wanted.contains(tile));
            queue.Update(away.wanted, 1, 90);
            queue.Update(view.wanted, 1, 90);
            auto retry = queue.Start(tile);
            Assert::IsTrue(queue.Current(retry));
            queue.Finish(retry, RenderCompletion::failed);
            Assert::IsTrue(queue.Blocked(tile));
            queue.Update(view.wanted, 2, 90);
            Assert::IsTrue(queue.Start(tile) != nullptr);
        }

        TEST_METHOD(FailedOrBlockedRequestsDoNotStarveOtherVisiblePages)
        {
            urpdf::PageRenderView view;
            const urpdf::ViewportGeometry viewport{ 513, 513, 256, 256 };
            for (int i = 0; i < 3; ++i) { view.AddPage(viewport, TargetPage(i), nullptr); }
            view.Prioritize();
            urpdf::PageRenderQueue queue;
            queue.Update(view.wanted, 3, 100);
            urpdf::PageRenderQueue::Ticket pending;
            int attempts = 0;
            const auto pump = [&]
            {
                queue.Dispatch(view, [](auto const&) { return false; }, [&](auto job, auto const&)
                {
                    ++attempts;
                    if (job->key.pageIndex == 0) { return urpdf::DispatchResult::failed; }
                    if (job->key.pageIndex == 1) { return urpdf::DispatchResult::noSpace; }
                    pending = job;
                    return urpdf::DispatchResult::queued;
                });
            };
            pump();
            Assert::IsTrue(pending && pending->key.pageIndex == 2);
            queue.Finish(pending, urpdf::RenderCompletion::rejected);
            queue.Update(view.wanted, 3, 100);
            pump();
            Assert::AreEqual(3, attempts);
            queue.Update(view.wanted, 3, 90);
            pump();
            Assert::AreEqual(5, attempts);
            queue.Finish(pending, urpdf::RenderCompletion::failed);
            pump();
            Assert::AreEqual(5, attempts);
        }

        TEST_METHOD(NavigationRetiresDetailsWhenRecyclingPagesOrReturningToFullPage)
        {
            const urpdf::ViewportGeometry viewport{ 513, 513, 256, 256 };
            const auto tiled = ViewAt(513, 256);
            const auto detail = tiled.requests[1].key;
            urpdf::PageRenderQueue queue;
            queue.Update(tiled.wanted, 1, 0);
            auto job = queue.Start(detail);
            Assert::IsTrue(queue.Current(job));
            auto moved = ViewAt(769, 256);
            Assert::IsTrue(moved.wanted.at(detail) == urpdf::BitmapPriority::prefetch);
            queue.Update(moved.wanted, 1, 0);
            Assert::IsTrue(queue.Current(job)); // Still useful to the cache, no longer visible.

            auto page = TargetPage();
            page.plan = { urpdf::PageRenderMode::fullPage, page.base.renderScaleBucket,
                { 0, 0, 4096, 4096 }, std::nullopt };
            page.base.kind = urpdf::PageBitmapKind::fullPage;
            urpdf::PageRenderView fitted;
            fitted.AddPage(viewport, page, &PreviewGeometry);
            queue.Update(fitted.wanted, 1, 0);
            Assert::IsTrue(job->cancelled->load());
            Assert::IsTrue(fitted.requests.size() == 1 && !fitted.requests.front().tile);
            queue.Finish(job, urpdf::RenderCompletion::cancelled);

            queue.Update(tiled.wanted, 1, 0);
            auto restored = queue.Start(detail);
            auto other = TargetPage();
            other.base.documentId = 2;
            urpdf::PageRenderView reused;
            reused.AddPage(viewport, other, nullptr);
            queue.Update(reused.wanted, 1, 0);
            Assert::IsFalse(queue.Current(restored));
            Assert::IsFalse(reused.wanted.contains(detail));
            Assert::IsTrue(reused.requests.size() == 1 && reused.requests.front().key == other.base);
        }

        TEST_METHOD(OneReservationUntilUiConsumesOrDiscardsResult)
        {
            urpdf::PageRenderQueue queue;
            urpdf::TileBufferSlot slot;
            auto view = ViewAt(513);
            queue.Update(view.wanted, 1, 0);
            urpdf::PageRenderQueue::Ticket job;
            urpdf::TileBufferSlot::Ticket buffer;
            int submissions = 0;
            const auto pump = [&]
            {
                queue.Dispatch(view, [](auto const& request) { return !request.tile; },
                    [&](auto ticket, auto const& request)
                    {
                        ++submissions;
                        job = ticket;
                        buffer = slot.TryReserve(job->key, request.tile->renderBounds);
                        return buffer ? urpdf::DispatchResult::queued : urpdf::DispatchResult::failed;
                    });
            };
            pump();
            Assert::IsTrue(bool(buffer));
            view = ViewAt(2049);
            queue.Update(view.wanted, 1, 0);
            pump();
            Assert::AreEqual(1, submissions);
            Assert::IsTrue(job->cancelled->load());
            buffer.reset();
            queue.Finish(job, urpdf::RenderCompletion::cancelled);
            pump();
            Assert::AreEqual(2, submissions);
            Assert::IsTrue(buffer && queue.Current(job));
        }
    };
}
