#include "CppUnitTest.h"
#include "Pdf/MuPdfRuntime.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <future>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    static_assert(!std::is_copy_constructible_v<urpdf::MuPdfRuntime>);
    static_assert(!std::is_copy_assignable_v<urpdf::MuPdfRuntime>);
    static_assert(!std::is_move_constructible_v<urpdf::MuPdfRuntime>);
    static_assert(!std::is_move_assignable_v<urpdf::MuPdfRuntime>);
    static_assert(FZ_ENABLE_ICC == 0,
        "MuPDF headers must match the pinned vcpkg libmupdf port (FZ_ENABLE_ICC=0 via MuPdf.props).");

    namespace
    {
        bool RecognizesPdf(fz_context* context)
        {
            bool recognized = false;
            fz_try(context)
            {
                recognized = fz_recognize_document(context, "document.pdf") != nullptr;
            }
            fz_catch(context)
            {
                fz_report_error(context);
                return false;
            }
            return recognized;
        }

        // Translate longjmp into a C++ exception before unwinding context owners.
        void ThrowWorkerError(fz_context* context)
        {
            fz_try(context)
            {
                fz_throw(context, FZ_ERROR_GENERIC, "expected worker error");
            }
            fz_catch(context)
            {
                int code = 0;
                throw std::runtime_error(fz_convert_error(context, &code));
            }
        }

        fz_document* OpenTestDocument(fz_context* context)
        {
            static constexpr unsigned char pdf[] =
                "%PDF-1.4\n"
                "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
                "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
                "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << >> >>\nendobj\n"
                "xref\n0 4\n0000000000 65535 f \n0000000009 00000 n \n"
                "0000000058 00000 n \n0000000115 00000 n \n"
                "trailer\n<< /Size 4 /Root 1 0 R >>\nstartxref\n203\n%%EOF\n";
            fz_stream* stream = nullptr;
            fz_document* document = nullptr;
            fz_var(stream);
            fz_try(context)
            {
                stream = fz_open_memory(context, pdf, sizeof(pdf) - 1);
                document = fz_open_document_with_stream(context, "application/pdf", stream);
            }
            fz_always(context)
            {
                fz_drop_stream(context, stream);
            }
            fz_catch(context)
            {
                int code = 0;
                throw std::runtime_error(fz_convert_error(context, &code));
            }
            return document;
        }

        struct TestDocument
        {
            explicit TestDocument(std::shared_ptr<urpdf::MuPdfRuntime> owner)
                : runtime(std::move(owner)), context(runtime->CloneContext()), document(OpenTestDocument(context.get())) {}
            ~TestDocument() { fz_drop_document(context.get(), document); }

            std::shared_ptr<urpdf::MuPdfRuntime> runtime;
            urpdf::MuPdfRuntime::Context context;
            fz_document* document;
        };

        int CountTestPages(fz_context* context, fz_document* document)
        {
            int count = 0;
            fz_try(context) { count = fz_count_pages(context, document); }
            fz_catch(context)
            {
                int code = 0;
                throw std::runtime_error(fz_convert_error(context, &code));
            }
            return count;
        }

        // Reserves distinct poisoned padding after every allocation and records requested sizes
        // so tests can verify MuPDF's compiled fz_context size matches consumer headers.
        class GuardedMuPdfAllocator final
        {
        public:
            static constexpr std::size_t GuardBytes = 32;

            fz_alloc_context Context() noexcept
            {
                return fz_alloc_context{ this, &MallocCallback, &ReallocCallback, &FreeCallback };
            }

            std::optional<std::size_t> FindRequestedSize(const void* pointer) const
            {
                std::lock_guard lock(m_mutex);
                auto it = m_allocations.find(pointer);
                if (it == m_allocations.end())
                {
                    return std::nullopt;
                }
                return it->second.requestedSize;
            }

            bool GuardIntact(const void* pointer) const
            {
                std::lock_guard lock(m_mutex);
                auto it = m_allocations.find(pointer);
                if (it == m_allocations.end())
                {
                    return false;
                }
                return CheckGuardLocked(pointer, it->second);
            }

            bool HasCorruptedGuard() const
            {
                std::lock_guard lock(m_mutex);
                return m_guardCorrupted;
            }

            std::size_t LiveAllocationCount() const
            {
                std::lock_guard lock(m_mutex);
                return m_allocations.size();
            }

        private:
            struct AllocationRecord
            {
                std::size_t requestedSize = 0;
                unsigned char guardFill = 0;
            };

            static void* MallocCallback(void* user, std::size_t size)
            {
                return static_cast<GuardedMuPdfAllocator*>(user)->Allocate(size);
            }

            static void* ReallocCallback(void* user, void* pointer, std::size_t size)
            {
                return static_cast<GuardedMuPdfAllocator*>(user)->Reallocate(pointer, size);
            }

            static void FreeCallback(void* user, void* pointer)
            {
                static_cast<GuardedMuPdfAllocator*>(user)->Free(pointer);
            }

            static void FillGuard(void* pointer, const AllocationRecord& record) noexcept
            {
                auto* guard = static_cast<unsigned char*>(pointer) + record.requestedSize;
                std::memset(guard, record.guardFill, GuardBytes);
            }

            static bool CheckGuardLocked(const void* pointer, const AllocationRecord& record) noexcept
            {
                const auto* guard = static_cast<const unsigned char*>(pointer) + record.requestedSize;
                for (std::size_t index = 0; index < GuardBytes; ++index)
                {
                    if (guard[index] != record.guardFill)
                    {
                        return false;
                    }
                }
                return true;
            }

            void* Allocate(std::size_t size)
            {
                if (size > (std::numeric_limits<std::size_t>::max)() - GuardBytes)
                {
                    return nullptr;
                }

                void* pointer = std::malloc(size + GuardBytes);
                if (!pointer)
                {
                    return nullptr;
                }

                std::lock_guard lock(m_mutex);
                const unsigned char fill = static_cast<unsigned char>(0xA0u + (m_nextFill++ % 0x5Fu));
                const AllocationRecord record{ size, fill };
                FillGuard(pointer, record);
                m_allocations.emplace(pointer, record);
                return pointer;
            }

            void* Reallocate(void* pointer, std::size_t newSize)
            {
                if (!pointer)
                {
                    return Allocate(newSize);
                }
                if (newSize == 0)
                {
                    Free(pointer);
                    return nullptr;
                }
                if (newSize > (std::numeric_limits<std::size_t>::max)() - GuardBytes)
                {
                    return nullptr;
                }

                unsigned char fill = 0;
                {
                    std::lock_guard lock(m_mutex);
                    auto it = m_allocations.find(pointer);
                    if (it != m_allocations.end())
                    {
                        if (!CheckGuardLocked(pointer, it->second))
                        {
                            m_guardCorrupted = true;
                        }
                        fill = it->second.guardFill;
                    }
                    else
                    {
                        fill = static_cast<unsigned char>(0xA0u + (m_nextFill++ % 0x5Fu));
                    }
                }

                void* resized = std::realloc(pointer, newSize + GuardBytes);
                if (!resized)
                {
                    return nullptr;
                }

                std::lock_guard lock(m_mutex);
                if (resized != pointer)
                {
                    m_allocations.erase(pointer);
                }
                const AllocationRecord record{ newSize, fill };
                FillGuard(resized, record);
                m_allocations[resized] = record;
                return resized;
            }

            void Free(void* pointer)
            {
                if (!pointer)
                {
                    return;
                }

                {
                    std::lock_guard lock(m_mutex);
                    auto it = m_allocations.find(pointer);
                    if (it != m_allocations.end())
                    {
                        if (!CheckGuardLocked(pointer, it->second))
                        {
                            m_guardCorrupted = true;
                        }
                        m_allocations.erase(it);
                    }
                }

                std::free(pointer);
            }

            mutable std::mutex m_mutex;
            std::unordered_map<const void*, AllocationRecord> m_allocations;
            std::size_t m_nextFill = 0;
            bool m_guardCorrupted = false;
        };

        void LockTestMuPdf(void* user, int lock)
        {
            static_cast<std::mutex*>(user)[lock].lock();
        }

        void UnlockTestMuPdf(void* user, int lock)
        {
            static_cast<std::mutex*>(user)[lock].unlock();
        }
    }

    TEST_CLASS(MuPdfRuntimeTests)
    {
    public:
        TEST_METHOD(ShutdownWaitsForDocumentCleanupWithoutRunningQueuedUiCallback)
        {
            auto processOwner = std::make_shared<urpdf::MuPdfRuntime>();
            auto windowOwner = processOwner;
            auto windowContext = windowOwner->CloneContext();
            auto document = std::make_shared<TestDocument>(windowOwner);
            auto workerContext = processOwner->CloneContext();
            std::weak_ptr<urpdf::MuPdfRuntime> runtimeLifetime = processOwner;
            std::weak_ptr<TestDocument> documentLifetime = document;
            std::promise<void> entered;
            std::promise<void> finish;
            auto gate = finish.get_future();
            std::function<void()> queuedUiCallback;
            bool cleanedBeforePublication = false;
            int publishedPages = 0;
            auto registration = processOwner->Work().TryRegister();
            auto worker = std::async(std::launch::async,
                [&, registration = std::move(registration), document = std::move(document),
                    context = std::move(workerContext)]() mutable
                {
                    auto work = std::optional([&, document = std::move(document), context = std::move(context)]
                        {
                            entered.set_value();
                            gate.wait();
                            return CountTestPages(context.get(), document->document);
                        });
                    auto publish = [&](std::optional<int> pages, std::exception_ptr error)
                        {
                            cleanedBeforePublication = documentLifetime.expired();
                            publishedPages = pages && !error ? *pages : 0;
                            queuedUiCallback = [pages] { (void)pages; };
                        };
                    urpdf::ExecuteTrackedWork(std::move(registration), work, publish);
                });
            entered.get_future().wait();
            processOwner->Work().Stop();
            windowContext.reset();
            windowOwner.reset();
            finish.set_value();
            processOwner->Work().Wait();
            worker.get();
            Assert::IsTrue(cleanedBeforePublication);
            Assert::IsTrue(documentLifetime.expired());
            Assert::AreEqual(1, publishedPages);
            Assert::IsTrue(static_cast<bool>(queuedUiCallback));
            Assert::IsFalse(runtimeLifetime.expired());
            processOwner.reset();
            Assert::IsTrue(runtimeLifetime.expired());
        }

        TEST_METHOD(TrackedMuPdfErrorReleasesDocumentAndClonesBeforeShutdownCompletes)
        {
            auto runtime = std::make_shared<urpdf::MuPdfRuntime>();
            auto reference = runtime->CloneContext();
            const int initialCount = reference->master->context_count;
            auto document = std::make_shared<TestDocument>(runtime);
            std::weak_ptr<TestDocument> documentLifetime = document;
            auto context = runtime->CloneContext();
            bool errorPublishedAfterCleanup = false;
            auto registration = runtime->Work().TryRegister();
            auto worker = std::async(std::launch::async,
                [&, registration = std::move(registration), document = std::move(document), context = std::move(context)]() mutable
                {
                    auto work = std::optional([document = std::move(document), context = std::move(context)]() -> int
                        {
                            ThrowWorkerError(context.get());
                            return 0;
                        });
                    auto publish = [&](std::optional<int> result, std::exception_ptr error)
                        {
                            errorPublishedAfterCleanup = !result && error && documentLifetime.expired();
                        };
                    urpdf::ExecuteTrackedWork(std::move(registration), work, publish);
                });
            runtime->Work().Stop();
            runtime->Work().Wait();
            worker.get();
            Assert::IsTrue(errorPublishedAfterCleanup);
            Assert::AreEqual(initialCount, reference->master->context_count);
        }

        TEST_METHOD(ClonesShareResourcesAndLocks)
        {
            auto runtime = std::make_shared<urpdf::MuPdfRuntime>();
            auto first = runtime->CloneContext();
            auto second = runtime->CloneContext();

            Assert::IsTrue(first.get() != second.get(), L"Cloned MuPDF contexts must be distinct objects.");
            // These fields are exposed by the installed MuPDF headers.
            Assert::IsNotNull(first->store, L"First cloned context store must not be null.");
            Assert::IsTrue(first->store == second->store, L"Cloned contexts must share the same MuPDF resource store.");
            Assert::IsNotNull(first->glyph_cache, L"First cloned context glyph cache must not be null.");
            Assert::IsTrue(first->glyph_cache == second->glyph_cache, L"Cloned contexts must share the same MuPDF glyph cache.");
            Assert::IsTrue(
                static_cast<const void*>(first->store) != static_cast<const void*>(first->glyph_cache),
                L"Context store and glyph cache must be distinct.");
            Assert::IsTrue(first->locks.user == second->locks.user, L"Cloned contexts must share the same lock user pointer.");
            Assert::IsTrue(first->locks.lock == second->locks.lock, L"Cloned contexts must share the same lock callback.");
            Assert::IsTrue(first->locks.unlock == second->locks.unlock, L"Cloned contexts must share the same unlock callback.");
            Assert::IsNotNull(first->locks.user, L"Cloned context lock user pointer must not be null.");
            Assert::IsTrue(RecognizesPdf(first.get()), L"First cloned context must recognize PDF documents.");
            Assert::IsTrue(RecognizesPdf(second.get()), L"Second cloned context must recognize PDF documents.");
        }

        TEST_METHOD(ContextLayoutMatchesMuPdfAllocationSize)
        {
            GuardedMuPdfAllocator allocator;
            const fz_alloc_context allocContext = allocator.Context();
            std::array<std::mutex, FZ_LOCK_MAX> mutexes;
            fz_locks_context locks{ mutexes.data(), &LockTestMuPdf, &UnlockTestMuPdf };

            {
                urpdf::MuPdfRuntime::Context base{
                    fz_new_context(&allocContext, &locks, FZ_STORE_DEFAULT),
                    &fz_drop_context };
                Assert::IsNotNull(base.get(), L"fz_new_context must succeed with the guarded allocator.");

                urpdf::MuPdfRuntime::Context first{ fz_clone_context(base.get()), &fz_drop_context };
                urpdf::MuPdfRuntime::Context second{ fz_clone_context(base.get()), &fz_drop_context };
                Assert::IsNotNull(first.get(), L"First fz_clone_context must succeed with the guarded allocator.");
                Assert::IsNotNull(second.get(), L"Second fz_clone_context must succeed with the guarded allocator.");

                const auto baseAllocationSize = allocator.FindRequestedSize(base.get());
                const auto firstAllocationSize = allocator.FindRequestedSize(first.get());
                const auto secondAllocationSize = allocator.FindRequestedSize(second.get());

                Assert::IsTrue(baseAllocationSize.has_value(), L"Base fz_context allocation must be recorded by the custom allocator.");
                Assert::IsTrue(firstAllocationSize.has_value(), L"First cloned fz_context allocation must be recorded by the custom allocator.");
                Assert::IsTrue(secondAllocationSize.has_value(), L"Second cloned fz_context allocation must be recorded by the custom allocator.");

                Assert::AreEqual(sizeof(fz_context), *baseAllocationSize,
                    L"Base fz_context allocation size must match consumer sizeof(fz_context).");
                Assert::AreEqual(sizeof(fz_context), *firstAllocationSize,
                    L"First cloned fz_context allocation size must match consumer sizeof(fz_context).");
                Assert::AreEqual(sizeof(fz_context), *secondAllocationSize,
                    L"Second cloned fz_context allocation size must match consumer sizeof(fz_context).");

                Assert::IsNotNull(base->store, L"Base context store must not be null.");
                Assert::IsNotNull(base->glyph_cache, L"Base context glyph cache must not be null.");
                Assert::IsTrue(
                    static_cast<const void*>(base->store) != static_cast<const void*>(base->glyph_cache),
                    L"Base context store and glyph cache must be distinct.");
                Assert::IsTrue(first->store == base->store, L"First clone must share the base context resource store.");
                Assert::IsTrue(second->store == base->store, L"Second clone must share the base context resource store.");
                Assert::IsTrue(first->glyph_cache == base->glyph_cache, L"First clone must share the base context glyph cache.");
                Assert::IsTrue(second->glyph_cache == base->glyph_cache, L"Second clone must share the base context glyph cache.");
                Assert::IsTrue(first->locks.user == locks.user, L"First clone must preserve the lock user pointer.");
                Assert::IsTrue(second->locks.user == locks.user, L"Second clone must preserve the lock user pointer.");

                Assert::IsTrue(allocator.GuardIntact(base.get()), L"Base context trailing guard bytes must stay intact.");
                Assert::IsTrue(allocator.GuardIntact(first.get()), L"First clone trailing guard bytes must stay intact.");
                Assert::IsTrue(allocator.GuardIntact(second.get()), L"Second clone trailing guard bytes must stay intact.");
            }

            Assert::IsFalse(allocator.HasCorruptedGuard(), L"No MuPDF allocation may overwrite its trailing guard bytes.");
            Assert::AreEqual<std::size_t>(0, allocator.LiveAllocationCount(),
                L"Dropping all MuPDF contexts must release every allocation made through the custom allocator.");
        }

        TEST_METHOD(RemainingOwnerKeepsRuntimeAliveAfterWindowOwnerIsReleased)
        {
            auto appOwner = std::make_shared<urpdf::MuPdfRuntime>();
            std::weak_ptr<urpdf::MuPdfRuntime> lifetime = appOwner;
            auto documentOwner = appOwner;
            auto windowContext = appOwner->CloneContext();
            auto documentContext = documentOwner->CloneContext();

            windowContext.reset();
            appOwner.reset();

            Assert::IsFalse(lifetime.expired());
            Assert::IsTrue(RecognizesPdf(documentContext.get()));
            documentContext.reset();
            documentOwner.reset();
            Assert::IsTrue(lifetime.expired());
        }

        TEST_METHOD(ConcurrentCloneCreationAndDestruction)
        {
            auto runtime = std::make_shared<urpdf::MuPdfRuntime>();
            auto reference = runtime->CloneContext();
            auto* store = reference->store;
            void* locks = reference->locks.user;
            std::vector<std::future<bool>> workers;
            for (int worker = 0; worker < 8; ++worker)
            {
                workers.push_back(std::async(std::launch::async, [runtime, store, locks]
                {
                    for (int iteration = 0; iteration < 100; ++iteration)
                    {
                        auto context = runtime->CloneContext();
                        if (context->store != store || context->locks.user != locks || !RecognizesPdf(context.get()))
                        {
                            return false;
                        }
                    }
                    return true;
                }));
            }
            for (auto& worker : workers)
            {
                Assert::IsTrue(worker.get());
            }
        }

        TEST_METHOD(PreparedContextAndOwnerSurviveTransferToWorker)
        {
            auto runtime = std::make_shared<urpdf::MuPdfRuntime>();
            std::weak_ptr<urpdf::MuPdfRuntime> lifetime = runtime;
            auto preparedContext = runtime->CloneContext();
            std::promise<void> start;
            bool keptAlive = false;
            bool recognized = false;
            {
                auto worker = std::async(std::launch::async,
                    [owner = runtime, context = std::move(preparedContext), gate = start.get_future()]() mutable
                    {
                        auto workerContext = std::move(context);
                        gate.get();
                        return RecognizesPdf(workerContext.get());
                    });
                runtime.reset();
                keptAlive = !lifetime.expired();
                start.set_value();
                recognized = worker.get();
            }
            Assert::IsTrue(keptAlive);
            Assert::IsTrue(recognized);
            Assert::IsTrue(lifetime.expired());
        }

        TEST_METHOD(ContextCanBeReusedAfterConvertedMuPdfError)
        {
            auto runtime = std::make_shared<urpdf::MuPdfRuntime>();
            auto context = runtime->CloneContext();
            Assert::ExpectException<std::runtime_error>([&context] { ThrowWorkerError(context.get()); });
            Assert::AreEqual(static_cast<int>(FZ_ERROR_NONE), context->error.errcode);
            Assert::IsTrue(RecognizesPdf(context.get()));
        }

        TEST_METHOD(WorkerErrorReleasesPreparedCloneAndPreservesOtherContext)
        {
            auto runtime = std::make_shared<urpdf::MuPdfRuntime>();
            auto reference = runtime->CloneContext();
            // Observe MuPDF's family count only while no worker is running.
            const int initialCount = reference->master->context_count;
            {
                auto preparedContext = runtime->CloneContext();
                auto worker = std::async(std::launch::async,
                    [owner = runtime, context = std::move(preparedContext)]() mutable
                    {
                        auto workerContext = std::move(context);
                        ThrowWorkerError(workerContext.get());
                    });
                Assert::ExpectException<std::runtime_error>([&worker] { worker.get(); });
            }
            Assert::AreEqual(initialCount, reference->master->context_count);
            Assert::IsTrue(RecognizesPdf(reference.get()));
            auto nextContext = runtime->CloneContext();
            Assert::IsTrue(RecognizesPdf(nextContext.get()));
        }
    };
}
