#include "CppUnitTest.h"
#include "Core/PageRenderQueue.h"
#include "Core/TileBufferSlot.h"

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
