#include "CppUnitTest.h"
#include "Core/BitmapLru.h"
#include "Core/TileBufferSlot.h"

#include <array>
#include <limits>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        using Key = urpdf::PageBitmapCacheKey;
        using Kind = urpdf::PageBitmapKind;
        using Priority = urpdf::BitmapPriority;
        constexpr Key Full{ 7, 0, 0, 10 };
        constexpr Key PreviewKey{ 7, 0, 0, 10, Kind::preview };

        constexpr urpdf::PageTileOptions Square{ { 512, 512 }, 1, 1 };

        constexpr Key Tile(std::int64_t column, std::int64_t row = 0)
        {
            return urpdf::MakeTileCacheKey(7, 0, 0, 10, column, row, Square);
        }
    }

    TEST_CLASS(PageBitmapCacheTests)
    {
    public:
        TEST_METHOD(PreviousLayerAndReplacementShareOneBudgetUntilSwap)
        {
            urpdf::BitmapLru<int> cache(12);
            const auto old = Tile(0);
            auto next = old;
            ++next.renderScaleBucket;
            auto last = next;
            ++last.column;
            cache.SetView({ { PreviewKey, Priority::preview }, { old, Priority::retainedBitmap },
                { next, Priority::visibleTile }, { last, Priority::visibleTile } });
            Assert::IsTrue(cache.Store(PreviewKey, 1, 4));
            Assert::IsTrue(cache.Store(old, 2, 4));
            Assert::IsTrue(cache.Store(next, 3, 4));
            Assert::IsFalse(cache.CanStore(last, 4));
            Assert::IsTrue(cache.Contains(old));
            cache.SetView({ { PreviewKey, Priority::preview }, { next, Priority::visibleTile },
                { last, Priority::visibleTile } });
            Assert::IsTrue(cache.Store(last, 4, 4));
            Assert::IsFalse(cache.Contains(old));
            Assert::IsTrue(cache.GetMetrics().peakBytes == 12);
        }

        TEST_METHOD(DisplayedBasesOnlyYieldToTheirOwnVisibleReplacement)
        {
            urpdf::BitmapLru<int> cache(20);
            const Key neighbor{ 7, 1, 0, 10, Kind::preview };
            const Key anotherDocument{ 8, 0, 0, 10, Kind::preview };
            cache.SetView({ { Full, Priority::displayedBase }, { neighbor, Priority::preview },
                { anotherDocument, Priority::preview }, { PreviewKey, Priority::prefetch },
                { Tile(0), Priority::visibleTile } });
            Assert::IsTrue(cache.Store(Full, 1, 12));
            Assert::IsTrue(cache.Store(Tile(0), 2, 8));
            Assert::IsFalse(cache.CanStore(anotherDocument, 9));
            Assert::IsFalse(cache.Store(neighbor, 3, 10));
            Assert::IsFalse(cache.Store(PreviewKey, 4, 8));
            Assert::IsTrue(cache.Contains(Full) && cache.Contains(Tile(0)));
            Assert::IsTrue(cache.Store(neighbor, 5, 8));
            Assert::IsTrue(cache.Contains(Full) && !cache.Contains(Tile(0)));
            cache.SetView({ { Full, Priority::displayedBase }, { neighbor, Priority::displayedBase },
                { PreviewKey, Priority::preview } });
            Assert::IsTrue(cache.Store(PreviewKey, 6, 12));
            Assert::IsTrue(cache.Contains(neighbor) && !cache.Contains(Full));
            Assert::IsTrue(cache.GetMetrics().peakBytes == 20);
        }

        TEST_METHOD(IsolatesKindsDocumentsPagesRotationsScalesAndTileCoordinates)
        {
            const std::array keys{
                Full, PreviewKey, Tile(0), Tile(1), Tile(0, 1), Tile(1LL << 33),
                urpdf::MakeTileCacheKey(8, 0, 0, 10, 0, 0, Square),
                urpdf::MakeTileCacheKey(7, 1, 0, 10, 0, 0, Square),
                urpdf::MakeTileCacheKey(7, 0, 90, 10, 0, 0, Square),
                urpdf::MakeTileCacheKey(7, 0, 0, 11, 0, 0, Square),
                urpdf::MakeTileCacheKey(7, 0, 0, 10, 0, 0, { { 256, 512 }, 1, 1 }),
                urpdf::MakeTileCacheKey(7, 0, 0, 10, 0, 0, { { 512, 256 }, 1, 1 }),
                urpdf::MakeTileCacheKey(7, 0, 0, 10, 0, 0, {}) };
            Assert::IsTrue(Full.size == urpdf::TileSize{} && PreviewKey.size == urpdf::TileSize{});
            Assert::IsTrue(Tile(0) == urpdf::MakeTileCacheKey(7, 0, 0, 10, 0, 0, { { 512, 512 }, 0, 1 }));
            urpdf::BitmapLru<std::size_t> cache;
            for (std::size_t i = 0; i < keys.size(); ++i) { Assert::IsTrue(cache.Store(keys[i], i, 4)); }
            for (std::size_t i = 0; i < keys.size(); ++i) { Assert::IsTrue(cache.Get(keys[i]) == i); }
            Assert::IsTrue(cache.GetMetrics().bytes == keys.size() * 4);
        }

        TEST_METHOD(ValidatesBothPaddedAxesAndChargesOnlyTheClippedBuffer)
        {
            urpdf::TileBufferSlot slot;
            const auto key = urpdf::MakeTileCacheKey(7, 0, 0, 10, 2, 3, { { 512, 256 }, 1, 1 });
            Assert::IsFalse(bool(slot.TryReserve(key, { 0, 0, 515, 1 })));
            Assert::IsFalse(bool(slot.TryReserve(key, { 0, 0, 1, 259 })));
            Assert::IsTrue(bool(slot.TryReserve(key, { -514, -258, 0, 0 })));
            Assert::IsFalse(bool(slot.Pending()));
            for (auto size : { urpdf::TileSize{ 8191, 1 }, urpdf::TileSize{ 1, 8191 },
                urpdf::TileSize{ 4096, 4096 }, urpdf::TileSize{ 0, 256 }, urpdf::TileSize{ 512, 0 } })
            {
                const auto invalid = urpdf::MakeTileCacheKey(7, 0, 0, 10, 0, 0, { size, 0, 1 });
                Assert::IsFalse(bool(slot.TryReserve(invalid, { 0, 0, 1, 1 })));
            }
            const auto edge = slot.TryReserve(key, { 1023, 767, 1300, 900 });
            Assert::IsTrue(edge && edge->key.size == urpdf::TileSize{ 512, 256 });
            Assert::IsTrue(edge->bufferBytes == 277 * 133 * 4);
        }

        TEST_METHOD(UsesLruWithinUnrequestedEntriesAndReusesTilesOnReturn)
        {
            urpdf::BitmapLru<int> cache(8);
            Assert::IsFalse(cache.GetMetrics().HitRate().has_value());
            cache.Store(Tile(0), 10, 4);
            cache.Store(Tile(1), 11, 4);
            Assert::IsTrue(cache.Get(Tile(0)) == 10);
            cache.Store(Tile(2), 12, 4);
            Assert::IsFalse(cache.Get(Tile(1)).has_value());
            Assert::AreEqual(0.5, cache.GetMetrics().HitRate().value());
            cache.SetView({ { Tile(0), Priority::visibleTile } });
            Assert::IsTrue(cache.Get(Tile(0)) == 10);
            Assert::IsTrue(cache.GetMetrics().evictions == 1);
        }

        TEST_METHOD(EvictsOldScaleAndOffscreenTilesBeforeCurrentPrefetch)
        {
            urpdf::BitmapLru<int> cache(12);
            auto old = Tile(0);
            old.renderScaleBucket--;
            cache.Store(Tile(1), 1, 4);
            cache.Store(old, 2, 4);
            cache.Store(Tile(2), 3, 4);
            cache.SetView({ { Tile(1), Priority::prefetch }, { Tile(0), Priority::visibleTile },
                { PreviewKey, Priority::preview } });
            Assert::IsTrue(cache.Store(Tile(0), 4, 8));
            Assert::IsTrue(cache.Contains(Tile(1)) && !cache.Contains(old) && !cache.Contains(Tile(2)));
            Assert::IsTrue(cache.Store(PreviewKey, 5, 4));
            Assert::IsTrue(cache.Contains(Tile(0)) && !cache.Contains(Tile(1)));
        }

        TEST_METHOD(SaturatedViewKeepsPreviewAndDoesNotCycleVisibleTiles)
        {
            urpdf::BitmapLru<int> cache(12);
            cache.SetView({ { PreviewKey, urpdf::VisibleBitmapPriority(PreviewKey) },
                { Tile(0), urpdf::VisibleBitmapPriority(Tile(0)) }, { Tile(1), Priority::visibleTile },
                { Tile(2), Priority::prefetch } });
            Assert::IsTrue(cache.Store(Tile(2), 1, 4));
            Assert::IsTrue(cache.Store(Tile(0), 2, 8));
            Assert::IsTrue(cache.Store(PreviewKey, 3, 4));
            for (int i = 0; i < 100; ++i)
            {
                Assert::IsFalse(cache.CanStore(Tile(1), 8));
                Assert::IsFalse(cache.CanStore(Tile(2), 4));
                Assert::IsFalse(cache.Store(Tile(1), i, 8));
                Assert::IsFalse(cache.Store(Tile(3), i, 4));
            }
            Assert::IsTrue(cache.Contains(PreviewKey) && cache.Contains(Tile(0)));
            Assert::IsTrue(cache.GetMetrics().peakBytes == 12 && cache.GetMetrics().evictions == 1);
            cache.SetView({ { PreviewKey, Priority::preview }, { Tile(1), Priority::visibleTile } });
            Assert::IsTrue(cache.Store(Tile(1), 4, 8));
            Assert::IsTrue(cache.Contains(PreviewKey) && !cache.Contains(Tile(0)));
        }

        TEST_METHOD(RejectsOversizeReplacementWithoutLosingExistingEntries)
        {
            urpdf::BitmapLru<int> cache(10);
            cache.SetView({ { Full, Priority::visiblePage }, { Tile(0), Priority::visibleTile } });
            cache.Store(Full, 1, 6);
            cache.Store(Tile(0), 2, 4);
            Assert::IsFalse(cache.Store(Tile(0), 3, 5));
            Assert::IsFalse(cache.Store(Full, 4, (std::numeric_limits<std::size_t>::max)()));
            Assert::IsTrue(cache.Get(Tile(0)) == 2 && cache.Get(Full) == 1);
            Assert::IsTrue(cache.Store(Full, 5, 8));
            Assert::IsTrue(cache.GetMetrics().bytes == 8 && !cache.Contains(Tile(0)));
            Assert::IsFalse(cache.Store(Full, 6, 0));
        }

        TEST_METHOD(ClearDocumentRemovesAllKindsAndReleasesCacheOwnership)
        {
            auto other = Full;
            other.documentId++;
            urpdf::BitmapLru<std::shared_ptr<int>> cache(20);
            auto ui = std::make_shared<int>(42);
            std::weak_ptr<int> weak = ui;
            cache.SetView({ { PreviewKey, Priority::preview }, { other, Priority::visiblePage } });
            for (auto key : { Full, PreviewKey, Tile(0) }) { cache.Store(key, ui, 4); }
            cache.Store(other, std::make_shared<int>(9), 4);
            cache.ClearDocument(7);
            Assert::IsTrue(cache.GetMetrics().bytes == 4 && cache.Contains(other));
            Assert::IsFalse(cache.IsRequested(PreviewKey));
            Assert::IsTrue(cache.IsRequested(other));
            Assert::IsFalse(weak.expired());
            ui.reset();
            Assert::IsTrue(weak.expired());
            cache.Clear();
            Assert::IsTrue(cache.GetMetrics().bytes == 0 && !cache.Contains(other));
        }

        TEST_METHOD(CountsActualOverlapAndPartialBuffersAndBoundsPendingCopies)
        {
            urpdf::TileBufferSlot slot;
            const urpdf::PixmapBounds region{ -513, -1, 1, 513 };
            auto worker = slot.TryReserve(Tile(0), region);
            Assert::IsTrue(worker && worker->bufferBytes == 514 * 514 * 4);
            auto callback = worker;
            worker.reset();
            Assert::IsFalse(bool(slot.TryReserve(Tile(0), region)));
            Assert::IsFalse(bool(slot.TryReserve(Tile(1), region)));
            callback.reset();
            Assert::IsFalse(bool(slot.Pending()));
            Assert::IsFalse(bool(slot.TryReserve(Full, region)));
            Assert::IsFalse(bool(slot.TryReserve(Tile(1), { 0, 0, 515, 512 })));
            Assert::IsFalse(bool(slot.TryReserve(Tile(1), { 0, 0, 0, 10 })));
            const auto edge = slot.TryReserve(Tile(1), { 511, 0, 530, 87 });
            Assert::IsTrue(edge && edge->bufferBytes == 19 * 87 * 4);
        }

        TEST_METHOD(DefaultBudgetIsHardEvenWhenEveryPageIsVisible)
        {
            urpdf::BitmapLru<int> cache;
            urpdf::BitmapView view;
            for (int page = 0; page < 6; ++page) { view[{ 1, page, 0, 1 }] = Priority::visiblePage; }
            cache.SetView(std::move(view));
            for (int page = 0; page < 6; ++page)
            {
                Assert::IsTrue(cache.Store({ 1, page, 0, 1 }, page, 64 * 1024 * 1024) == (page < 4));
            }
            Assert::IsTrue(cache.GetMetrics().bytes == 256ull * 1024 * 1024);
            Assert::IsTrue(cache.GetMetrics().rejected == 2);
        }
    };
}
