#include "CppUnitTest.h"
#include "TemporaryPdf.h"
#include "TileBoundaryPdf.h"
#include "Core/BackgroundWork.h"
#include "Pdf/MuPdfDocument.h"
#include "Pdf/MuPdfRuntime.h"

#include <atomic>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        struct DocumentLayout
        {
            int pageCount{ 0 };
            std::vector<fz_rect> pageBounds;
        };

        // Mirrors the document ownership of a tab: the tab's own clone opens and drops
        // the document, while the loading task reads it through a separate clone.
        struct TestTab
        {
            TestTab(std::shared_ptr<urpdf::MuPdfRuntime> owner, std::string documentPath)
                : runtime(std::move(owner)), context(runtime->CloneContext()), path(std::move(documentPath)) {}
            ~TestTab() { fz_drop_document(context.get(), document); }

            void Open() { if (!document) { document = urpdf::OpenPdfDocument(context.get(), path.c_str()); } }

            std::shared_ptr<urpdf::MuPdfRuntime> runtime;
            urpdf::MuPdfRuntime::Context context;
            std::mutex documentMutex;
            std::atomic<std::uint64_t> generation{ 1 };
            std::string path;
            fz_document* document{ nullptr };
        };

        constexpr std::string_view TestPdf =
            "%PDF-1.4\n"
            "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
            "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
            "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << >> >>\nendobj\n"
            "xref\n0 4\n0000000000 65535 f \n0000000009 00000 n \n"
            "0000000058 00000 n \n0000000115 00000 n \n"
            "trailer\n<< /Size 4 /Root 1 0 R >>\nstartxref\n203\n%%EOF\n";

        // Runs the same steps as a tab's loading task: open, count pages and read their bounds
        // in one document operation.
        DocumentLayout LoadLayout(TestTab& tab, fz_context* context)
        {
            DocumentLayout layout;
            urpdf::RunDocumentOperation(tab.documentMutex, tab.generation, 1, [&]
                {
                    tab.Open();
                    layout.pageCount = urpdf::CountDocumentPages(context, tab.document);
                    layout.pageBounds = urpdf::CollectPageBounds(context, tab.document, layout.pageCount);
                });
            return layout;
        }

        struct LoadOutcome
        {
            std::optional<DocumentLayout> layout;
            std::exception_ptr error;
            bool tabReleasedBeforePublication{ false };
        };

        std::future<LoadOutcome> StartLoad(std::shared_ptr<urpdf::MuPdfRuntime> const& runtime,
            std::shared_ptr<TestTab> tab, std::shared_future<void> gate = {})
        {
            std::weak_ptr<TestTab> tabLifetime = tab;
            auto registration = runtime->Work().TryRegister();
            auto context = runtime->CloneContext();
            return std::async(std::launch::async,
                [registration = std::move(registration), tab = std::move(tab), context = std::move(context), gate, tabLifetime]() mutable
                {
                    LoadOutcome outcome;
                    auto work = std::optional([tab = std::move(tab), context = std::move(context), gate]
                        {
                            if (gate.valid()) { gate.wait(); }
                            return LoadLayout(*tab, context.get());
                        });
                    auto publish = [&](std::optional<DocumentLayout> layout, std::exception_ptr error)
                        {
                            outcome.layout = std::move(layout);
                            outcome.error = error;
                            outcome.tabReleasedBeforePublication = tabLifetime.expired();
                        };
                    urpdf::ExecuteTrackedWork(std::move(registration), work, publish);
                    return outcome;
                });
        }
    }

    TEST_CLASS(MuPdfDocumentTests)
    {
    public:
        TEST_METHOD(OutlineIsEmptyWithoutBookmarks)
        {
            const TemporaryPdf fixture(TestPdf);
            TestTab tab(std::make_shared<urpdf::MuPdfRuntime>(), fixture.Utf8Path());
            tab.Open();
            Assert::IsTrue(urpdf::CollectOutline(tab.context.get(), tab.document, 1).empty());
        }

        TEST_METHOD(OutlinePreservesNestedHeadingsAndDestinations)
        {
            const TemporaryPdf fixture(BuildRasterTestPdf<6>({
                "<< /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >>",
                "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >>",
                "<< /Type /Outlines /First 5 0 R /Last 5 0 R /Count 2 >>",
                "<< /Title (Part) /Parent 4 0 R /First 6 0 R /Last 6 0 R /Count 1 >>",
                "<< /Title (Chapter) /Parent 5 0 R /Dest [3 0 R /XYZ 0 75 0] >>"
            }));
            TestTab tab(std::make_shared<urpdf::MuPdfRuntime>(), fixture.Utf8Path());
            tab.Open();
            auto entries = urpdf::CollectOutline(tab.context.get(), tab.document, 1);
            Assert::AreEqual<size_t>(2, entries.size());
            Assert::AreEqual(0, entries[0].pageNumber);
            Assert::IsTrue(entries[0].expanded);
            Assert::AreEqual(1, entries[1].depth);
            Assert::AreEqual(1, entries[1].pageNumber);
            Assert::IsTrue(entries[1].title == "Chapter");
            Assert::AreEqual(25.f, entries[1].y, 0.01f);
        }

        TEST_METHOD(OutlineRestoresDepthAndIgnoresExternalTargets)
        {
            const TemporaryPdf fixture(BuildRasterTestPdf<9>({
                "<< /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >>",
                "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >>",
                "<< /Type /Outlines /First 5 0 R /Last 9 0 R /Count 3 >>",
                "<< /Title (Part) /Parent 4 0 R /First 6 0 R /Last 6 0 R /Count -2 /Next 8 0 R >>",
                "<< /Title (Chapter) /Parent 5 0 R /First 7 0 R /Last 7 0 R /Count 1 /Dest [3 0 R /Fit] >>",
                "<< /Title (Section) /Parent 6 0 R /Dest [3 0 R /FitH 70] >>",
                "<< /Title <FEFF014100F30064017A> /Parent 4 0 R /Prev 5 0 R /Next 9 0 R /Dest [3 0 R /XYZ null null null] >>",
                "<< /Title (Site) /Parent 4 0 R /Prev 8 0 R /A << /S /URI /URI (https://example.org) >> >>"
            }));
            TestTab tab(std::make_shared<urpdf::MuPdfRuntime>(), fixture.Utf8Path());
            tab.Open();
            auto entries = urpdf::CollectOutline(tab.context.get(), tab.document, 1);
            Assert::AreEqual<size_t>(5, entries.size());
            Assert::IsFalse(entries[0].expanded);
            Assert::AreEqual(1, entries[1].pageNumber);
            Assert::AreEqual(2, entries[2].depth);
            Assert::AreEqual(0, entries[3].depth);
            Assert::IsTrue(entries[3].title == "\xC5\x81\xC3\xB3" "d\xC5\xBA");
            Assert::AreEqual(0, entries[4].pageNumber);
            Assert::AreEqual(0, urpdf::CollectOutline(tab.context.get(), tab.document, 0)[1].pageNumber);
        }

        TEST_METHOD(TemporaryDocumentsHaveIndependentLifetimes)
        {
            const TemporaryPdf first(TestPdf);
            std::filesystem::path secondPath;
            {
                const TemporaryPdf second(TestPdf);
                secondPath = second.Path();
                Assert::IsTrue(first.Path() != secondPath && std::filesystem::exists(secondPath));
            }
            Assert::IsTrue(std::filesystem::exists(first.Path()));
            Assert::IsFalse(std::filesystem::exists(secondPath.parent_path()));
        }

        TEST_METHOD(BackgroundLoadOpensDocumentWithUnicodePath)
        {
            auto runtime = std::make_shared<urpdf::MuPdfRuntime>();
            const TemporaryPdf fixture(TestPdf);
            auto tab = std::make_shared<TestTab>(runtime, fixture.Utf8Path());
            Assert::IsNull(tab->document);

            auto outcome = StartLoad(runtime, tab).get();
            Assert::IsFalse(static_cast<bool>(outcome.error));
            Assert::IsTrue(outcome.layout.has_value());
            Assert::AreEqual(1, outcome.layout->pageCount);
            Assert::AreEqual(std::size_t{ 1 }, outcome.layout->pageBounds.size());
            Assert::AreEqual(100.0f, outcome.layout->pageBounds[0].x1 - outcome.layout->pageBounds[0].x0);
            Assert::AreEqual(100.0f, outcome.layout->pageBounds[0].y1 - outcome.layout->pageBounds[0].y0);
            Assert::IsNotNull(tab->document);
        }

        TEST_METHOD(BackgroundLoadPublishesOpenErrorAndReleasesResources)
        {
            auto runtime = std::make_shared<urpdf::MuPdfRuntime>();
            auto reference = runtime->CloneContext();
            const int initialCount = reference->master->context_count;
            const TemporaryPdf missing;
            auto tab = std::make_shared<TestTab>(runtime, missing.Utf8Path());

            auto outcome = StartLoad(runtime, std::move(tab)).get();
            Assert::IsFalse(outcome.layout.has_value());
            Assert::IsTrue(static_cast<bool>(outcome.error));
            Assert::ExpectException<std::runtime_error>([&] { std::rethrow_exception(outcome.error); });
            Assert::IsTrue(outcome.tabReleasedBeforePublication);
            Assert::AreEqual(initialCount, reference->master->context_count);
            Assert::IsTrue(static_cast<bool>(runtime->Work().TryRegister()));
        }

        TEST_METHOD(ShutdownDuringBackgroundLoadWaitsForDocumentCleanup)
        {
            auto runtime = std::make_shared<urpdf::MuPdfRuntime>();
            std::weak_ptr<urpdf::MuPdfRuntime> runtimeLifetime = runtime;
            auto windowOwner = runtime;
            const TemporaryPdf fixture(TestPdf);
            auto tab = std::make_shared<TestTab>(windowOwner, fixture.Utf8Path());
            std::weak_ptr<TestTab> tabLifetime = tab;
            std::promise<void> finish;
            std::shared_future<void> gate = finish.get_future().share();

            auto load = StartLoad(runtime, std::move(tab), gate);
            runtime->Work().Stop();
            Assert::IsFalse(static_cast<bool>(runtime->Work().TryRegister()));
            windowOwner.reset();
            finish.set_value();
            runtime->Work().Wait();

            auto outcome = load.get();
            Assert::IsTrue(outcome.layout.has_value());
            Assert::IsTrue(outcome.tabReleasedBeforePublication);
            Assert::IsTrue(tabLifetime.expired());
            Assert::IsFalse(runtimeLifetime.expired());
            runtime.reset();
            Assert::IsTrue(runtimeLifetime.expired());
        }
    };
}
