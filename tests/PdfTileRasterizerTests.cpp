#include "CppUnitTest.h"
#include "Core/PageTileGeometry.h"
#include "Rendering/PdfPixmap.h"
#include "Pdf/MuPdfDocument.h"
#include "TileBoundaryPdf.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        namespace render = winrt::urPDF::implementation;

        fz_document* OpenFixture(fz_context* ctx, std::string const& bytes)
        {
            fz_stream* stream = nullptr;
            fz_document* document = nullptr;
            fz_var(stream);
            fz_try(ctx)
            {
                stream = fz_open_memory(ctx, reinterpret_cast<unsigned char const*>(bytes.data()), bytes.size());
                document = fz_open_document_with_stream(ctx, "application/pdf", stream);
            }
            fz_always(ctx) { fz_drop_stream(ctx, stream); }
            fz_catch(ctx) { throw std::runtime_error(fz_convert_error(ctx, nullptr)); }
            return document;
        }

        struct TileFixture
        {
            std::string bytes = TileBoundaryPdf(true);
            std::shared_ptr<urpdf::MuPdfRuntime> runtime = std::make_shared<urpdf::MuPdfRuntime>();
            urpdf::MuPdfRuntime::Context context = runtime->CloneContext();
            fz_document* document = OpenFixture(context.get(), bytes);
            render::PageDisplayListCache cache;
            std::mutex documentMutex;

            bool Record(std::shared_ptr<render::PdfTilePage> const& page, fz_document* doc)
            {
                return page->WithDisplayList(documentMutex, doc, [] { return false; }, [](auto*, bool, auto) {});
            }

            ~TileFixture()
            {
                cache.Clear();
                fz_drop_document(context.get(), document);
            }

            auto Own(fz_pixmap* pixmap) const
            {
                auto drop = [ctx = context.get()](fz_pixmap* pix) { fz_drop_pixmap(ctx, pix); };
                return std::unique_ptr<fz_pixmap, decltype(drop)>(pixmap, drop);
            }
        };

        void CompareTiles(TileFixture const& fixture, render::PdfTilePage const& page, double scale, int rotation,
            urpdf::PageTileOptions options = {})
        {
            const auto ctx = fixture.context.get();
            const int bucket = urpdf::RenderScaleBucket(scale);
            urpdf::PageRasterGeometry geometry;
            const auto full = fixture.Own(render::RenderPagePixmap(ctx, fixture.document, 0,
                { 0, 0, 896, 768 }, bucket, rotation, geometry));
            Assert::IsTrue(full != nullptr);
            const urpdf::PageRenderPlan plan{ urpdf::PageRenderMode::tiled, bucket, geometry.pixmapBounds, {} };
            const double width = full->w + 2.0;
            const double height = full->h + 2.0;
            const auto grid = urpdf::PageTileGrid::TryCreate({ 0, 0, width, height },
                { 0, 0, width, height }, geometry, plan, options);
            Assert::IsTrue(grid.has_value());
            const auto range = grid->Visible();
            std::vector<unsigned char> assembled(static_cast<std::size_t>(full->w) * full->h * 4);
            for (auto y = range.firstRow; y < range.endRow; ++y)
            {
                for (auto x = range.firstColumn; x < range.endColumn; ++x)
                {
                    const auto fragment = grid->Tile(x, y).value();
                    const auto box = fragment.renderBounds;
                    const auto content = fragment.contentBounds;
                    const auto tile = fixture.Own(page.Render(ctx, bucket, rotation, box));
                    Assert::IsTrue(tile != nullptr);
                    Assert::AreEqual(box.x0, tile->x);
                    Assert::AreEqual(box.y0, tile->y);
                    Assert::AreEqual(box.x1 - box.x0, tile->w);
                    Assert::AreEqual(box.y1 - box.y0, tile->h);
                    for (int line = content.y0; line < content.y1; ++line)
                    {
                        const auto offset = (line - full->y) * full->w + content.x0 - full->x;
                        const auto source = tile->samples + (line - tile->y) * tile->stride + (content.x0 - tile->x) * 4;
                        std::memcpy(assembled.data() + offset * 4, source, (content.x1 - content.x0) * 4);
                    }
                }
            }

            const auto inverse = urpdf::TryInvertPageRasterTransform(geometry.transform).value();
            int changed = 0;
            int peakStrokeDelta = 0;
            int resampled = 0;
            for (int y = 0; y < full->h; ++y)
            {
                for (int x = 0; x < full->w; ++x)
                {
                    const auto expected = full->samples + y * full->stride + x * 4;
                    const auto actual = assembled.data() + (y * full->w + x) * 4;
                    if (std::memcmp(expected, actual, 4) == 0) { continue; }
                    ++changed;
                    Assert::AreEqual(int(expected[3]), int(actual[3]));
                    const double px = x + full->x + 0.5;
                    const double py = y + full->y + 0.5;
                    const double u = px * inverse.a + py * inverse.c + inverse.e;
                    const double v = px * inverse.b + py * inverse.d + inverse.f;

                    // Clipped nearest-neighbor sampling can select the adjoining
                    // quadrant only at the two internal edges of the 2x2 image.
                    const bool imageEdge = u >= 432 && u <= 592 && v >= 432 && v <= 592
                        && (std::min)(std::abs(u - 512), std::abs(v - 512)) * scale <= 1.0;
                    if (imageEdge)
                    {
                        bool found = false;
                        for (int dy = -1; dy <= 1; ++dy)
                        {
                            for (int dx = -1; dx <= 1; ++dx)
                            {
                                if (x + dx < 0 || x + dx >= full->w || y + dy < 0 || y + dy >= full->h) { continue; }
                                const auto neighbor = expected + dy * full->stride + dx * 4;
                                if (std::memcmp(neighbor, actual, 4) == 0) { found = true; }
                            }
                        }
                        if (found) { ++resampled; continue; }
                    }
                    // Remaining differences must lie on the two diagonal strokes.
                    const double diagonal = u * 768 / 896;
                    Assert::IsTrue((std::min)(std::abs(v - diagonal), std::abs(v + diagonal - 768)) <= 2);
                    // At the stroke crossing the red/green boundary, compare
                    // black ink coverage even if the underlying quadrant changed.
                    const bool swapped = imageEdge && std::abs(u - 512) * scale <= 1 && v < 512
                        && expected[0] == 0 && actual[0] == 0
                        && ((expected[1] == 0 && actual[2] == 0) || (expected[2] == 0 && actual[1] == 0));
                    for (int c = 0; c < 3; ++c)
                    {
                        peakStrokeDelta = (std::max)(peakStrokeDelta, std::abs(expected[c] - actual[swapped && c != 0 ? 3 - c : c]));
                    }
                }
            }
            const auto message = std::to_wstring(scale) + L" / " + std::to_wstring(rotation)
                + L" / " + std::to_wstring(options.size.width) + L"x" + std::to_wstring(options.size.height)
                + L" overlap=" + std::to_wstring(options.overlap)
                + L": changed=" + std::to_wstring(changed) + L", stroke peak=" + std::to_wstring(peakStrokeDelta)
                + L", resampled=" + std::to_wstring(resampled);
            Logger::WriteMessage(message.c_str());
            Assert::IsTrue(changed * 100 < full->w * full->h && peakStrokeDelta <= 36, message.c_str());
        }
    }

    TEST_CLASS(PdfTileRasterizerTests)
    {
    public:
        TEST_METHOD(ReassemblesRotatedAndScaledTilesFromOneRecording)
        {
            TileFixture fixture;
            auto page = fixture.cache.Acquire(fixture.runtime, 0);
            Assert::IsTrue(fixture.Record(page, fixture.document));
            for (double scale : { 1.0, 1.375, 2.0 })
            {
                for (int rotation : { 0, 90, 180, 270 })
                {
                    Assert::IsTrue(fixture.cache.Acquire(fixture.runtime, 0) == page);
                    Assert::IsTrue(fixture.Record(page, nullptr)); // Already recorded, no document access.
                    CompareTiles(fixture, *page, scale, rotation);
                }
            }
        }

        TEST_METHOD(ReassemblesRectangularTilesWithoutCopyingOverlap)
        {
            TileFixture fixture;
            auto page = fixture.cache.Acquire(fixture.runtime, 0);
            Assert::IsTrue(fixture.Record(page, fixture.document));
            for (auto size : { urpdf::TileSize{ 512, 256 }, urpdf::TileSize{ 256, 512 },
                urpdf::TileSize{ 1024, 512 }, urpdf::TileSize{ 511, 257 } })
            {
                for (int rotation : { 0, 90, 180, 270 })
                {
                    for (int overlap : { 0, 1 })
                    {
                        CompareTiles(fixture, *page, 1.375, rotation, { size, 0, overlap });
                    }
                }
            }
        }

        TEST_METHOD(ClipsEdgesAndCompositesTransparencyOverOpaqueWhite)
        {
            TileFixture fixture;
            auto page = fixture.cache.Acquire(fixture.runtime, 0);
            Assert::IsTrue(fixture.Record(page, fixture.document));
            const auto tile = fixture.Own(page->Render(fixture.context.get(), urpdf::RenderScaleBucket(1),
                0, { 512, 512, 1024, 1024 }));
            Assert::IsTrue(tile != nullptr);
            Assert::AreEqual(384, tile->w);
            Assert::AreEqual(256, tile->h);
            const auto pixel = tile->samples + (640 - 512) * tile->stride + (530 - 512) * 4;
            Assert::IsTrue(pixel[0] >= 126 && pixel[0] <= 129 && pixel[1] == pixel[0]);
            Assert::IsTrue(pixel[2] == 255 && pixel[3] == 255);
        }

        TEST_METHOD(RejectsOversizedAndEmptyTilesWithoutPoisoningThePage)
        {
            TileFixture fixture;
            auto page = fixture.cache.Acquire(fixture.runtime, 0);
            auto* ctx = fixture.context.get();
            const int bucket = urpdf::RenderScaleBucket(16);
            Assert::IsFalse(fixture.Record(page, nullptr));
            Assert::IsTrue(fixture.Record(page, fixture.document));
            Assert::IsTrue(fixture.Own(page->Render(ctx, bucket, 0, { 0, 0, 14336, 12288 })) == nullptr);
            Assert::IsTrue(fixture.Own(page->Render(ctx, bucket, 0, { -512, -512, 0, 0 })) == nullptr);
            const auto valid = fixture.Own(page->Render(ctx, bucket, 90, { -12288, 0, -11776, 512 }));
            Assert::IsTrue(valid && valid->x == -12288 && valid->w == 512 && valid->h == 512);
        }

        TEST_METHOD(ActiveJobKeepsEvictedListUntilItsLastReferenceIsReleased)
        {
            TileFixture fixture;
            auto job = fixture.cache.Acquire(fixture.runtime, 0);
            Assert::IsTrue(fixture.cache.RecordedCount() == 0);
            Assert::IsTrue(fixture.Record(job, fixture.document));
            Assert::IsTrue(fixture.cache.RecordedCount() == 1);
            std::weak_ptr<render::PdfTilePage> weak = job;
            fixture.cache.Retain([](int index) { return index == 1 || index == 2; });
            Assert::IsTrue(fixture.cache.RecordedCount() == 0);
            Assert::IsTrue(fixture.cache.Acquire(fixture.runtime, 0) != job);
            fixture.cache.Clear();
            const auto pix = fixture.Own(job->Render(fixture.context.get(), urpdf::RenderScaleBucket(1), 0, { 0, 0, 32, 32 }));
            Assert::IsTrue(pix != nullptr);
            job.reset();
            Assert::IsTrue(weak.expired());
        }

        TEST_METHOD(ReplayReusesOneContextAndLeavesDocumentAvailableForSearchLinksAndExport)
        {
            TileFixture fixture;
            auto page = fixture.cache.Acquire(fixture.runtime, 0);
            fz_context* first{};
            auto replay = [&](fz_context* ctx, bool recorded, auto)
            {
                Assert::IsTrue(recorded == (first == nullptr));
                if (!first) { first = ctx; }
                Assert::IsTrue(ctx == first && ctx != fixture.context.get());
                auto reader = std::async(std::launch::async, [&]
                {
                    std::unique_lock lock(fixture.documentMutex, std::try_to_lock);
                    if (!lock) { return false; }
                    auto worker = fixture.runtime->CloneContext();
                    return !urpdf::SearchPage(worker.get(), fixture.document, 0, "Across").empty()
                        && urpdf::CollectPageLinks(worker.get(), fixture.document, 0).empty()
                        && !urpdf::ExtractPageImagePng(worker.get(), fixture.document, 0, 0).empty();
                });
                auto* pix = page->Render(ctx, urpdf::RenderScaleBucket(1), 0, { 0, 0, 512, 512 });
                Assert::IsNotNull(pix);
                fz_drop_pixmap(ctx, pix);
                Assert::IsTrue(reader.get());
            };
            Assert::IsTrue(page->WithDisplayList(fixture.documentMutex, fixture.document, [] { return false; }, replay));
            Assert::IsTrue(page->WithDisplayList(fixture.documentMutex, nullptr, [] { return false; }, replay));
        }

        TEST_METHOD(RecordedTileDoesNotQueueBehindAnotherDocumentOperation)
        {
            TileFixture fixture;
            auto page = fixture.cache.Acquire(fixture.runtime, 0);
            Assert::IsTrue(fixture.Record(page, fixture.document));
            std::unique_lock lock(fixture.documentMutex);
            auto worker = std::async(std::launch::async, [&, page]
            {
                return fixture.Record(page, nullptr);
            });
            const auto status = worker.wait_for(std::chrono::seconds(5));
            lock.unlock();
            Assert::IsTrue(worker.get() && status == std::future_status::ready);
        }

        TEST_METHOD(RetirementHandsOffOnlyIdleRecordingsAndSurvivesDispatchFailure)
        {
            TileFixture fixture;
            std::shared_ptr<render::PdfTilePage> retired;
            render::PageDisplayListCache cache([&](auto page) { retired = std::move(page); });
            auto active = cache.Acquire(fixture.runtime, 0);
            Assert::IsTrue(fixture.Record(active, fixture.document));
            cache.Retain([](int index) { return index == 0; });
            Assert::IsTrue(cache.RecordedCount() == 1);
            cache.Clear();
            Assert::IsTrue(!retired && active->IsRecorded());
            cache.Acquire(fixture.runtime, 1);
            cache.Clear();
            Assert::IsTrue(!retired);
            Assert::IsTrue(fixture.Record(cache.Acquire(fixture.runtime, 0), fixture.document));
            cache.Clear();
            Assert::IsTrue(retired && retired->IsRecorded() && cache.RecordedCount() == 0);

            render::PageDisplayListCache stopping([](auto) { throw std::runtime_error("pool stopped"); });
            auto page = stopping.Acquire(fixture.runtime, 0);
            Assert::IsTrue(fixture.Record(page, fixture.document));
            std::weak_ptr<render::PdfTilePage> weak = page;
            page.reset();
            stopping.Clear();
            Assert::IsTrue(weak.expired());
        }

        TEST_METHOD(CancellationAfterRecordingSkipsReplayAndKeepsTheListReusable)
        {
            TileFixture fixture;
            auto page = fixture.cache.Acquire(fixture.runtime, 0);
            bool replayed{};
            Assert::IsFalse(page->WithDisplayList(fixture.documentMutex, fixture.document,
                [&] { return page->IsRecorded(); }, [&](auto*, bool, auto) { replayed = true; }));
            Assert::IsFalse(replayed);
            Assert::IsTrue(fixture.Record(page, nullptr));
            fixture.cache.Retain([](int) { return false; });
            Assert::IsTrue(fixture.cache.RecordedCount() == 0);
            Assert::IsTrue(fixture.cache.Acquire(fixture.runtime, 0) != page);
        }

        TEST_METHOD(RecordingErrorsAndStaleJobsLeaveOtherSessionsIndependent)
        {
            TileFixture fixture;
            auto missing = fixture.cache.Acquire(fixture.runtime, 1);
            Assert::IsFalse(fixture.Record(missing, fixture.document));
            auto page = fixture.cache.Acquire(fixture.runtime, 0);
            render::PageDisplayListCache other;
            auto otherPage = other.Acquire(fixture.runtime, 0);
            Assert::IsTrue(page != otherPage);
            std::atomic<std::uint64_t> generation{ 2 };
            auto run = [&](std::uint64_t expected)
            {
                return page->WithDisplayList(fixture.documentMutex, fixture.document,
                    [&] { return generation.load() != expected; }, [](auto*, bool, auto) {});
            };
            Assert::IsFalse(run(1));
            Assert::IsFalse(fixture.Record(page, nullptr));
            Assert::IsTrue(run(2));
            Assert::IsTrue(fixture.Record(page, nullptr));
            Assert::IsFalse(fixture.Record(otherPage, nullptr));
        }
    };
}
