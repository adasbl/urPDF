#include "CppUnitTest.h"
#include "Startup/ActivationChannel.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace
{
    std::wstring UniqueTestPipeName(wchar_t const* suffix)
    {
        static std::atomic<std::uint64_t> counter{ 1 };
        const auto id = counter.fetch_add(1, std::memory_order_relaxed);
        return urpdf::BuildActivationPipeName(
            L"unit-test:" + std::to_wstring(::GetCurrentProcessId()) + L":" + std::to_wstring(id) + L":" + suffix);
    }
}

namespace urPDFTests
{
    TEST_CLASS(ActivationChannelTests)
    {
    public:
        TEST_METHOD(EncodeDecodeRoundTripsEmptySingleMultipleUnicodeAndUncPaths)
        {
            const std::vector<urpdf::ActivationPayload> cases = {
                { {} },
                { { L"C:\\Docs\\Alpha.pdf" } },
                { {
                    L"C:\\Dokumenty\\Dokument \u017ad\u017ab\u0142o \u0105\u0119 2.pdf",
                    L"\\\\server\\share\\Docs\\Manual.pdf",
                    L"D:\\Folder With Spaces\\Report.PDF",
                } },
            };

            for (auto const& expected : cases)
            {
                const auto encoded = urpdf::EncodeActivationPayload(expected);
                const auto decoded = urpdf::DecodeActivationPayload(encoded);
                Assert::IsTrue(decoded.has_value());
                Assert::IsTrue(*decoded == expected);
            }
        }

        TEST_METHOD(DecodeRejectsMalformedTruncatedAndTrailingBytes)
        {
            Assert::IsFalse(urpdf::DecodeActivationPayload({}).has_value());

            const urpdf::ActivationPayload sample{ { L"C:\\Docs\\Alpha.pdf" } };
            const auto valid = urpdf::EncodeActivationPayload(sample);

            // Truncated header and truncated body.
            for (std::size_t size : { std::size_t{ 4 }, std::size_t{ 11 }, valid.size() - 1 })
            {
                Assert::IsFalse(urpdf::DecodeActivationPayload({ valid.data(), size }).has_value());
            }

            // Wrong magic.
            auto badMagic = valid;
            badMagic[0] ^= 0xFFu;
            Assert::IsFalse(urpdf::DecodeActivationPayload(badMagic).has_value());

            // Wrong version.
            auto badVersion = valid;
            badVersion[4] = 99u;
            Assert::IsFalse(urpdf::DecodeActivationPayload(badVersion).has_value());

            // Extra trailing bytes.
            auto trailing = valid;
            trailing.push_back(0u);
            Assert::IsFalse(urpdf::DecodeActivationPayload(trailing).has_value());
        }

        TEST_METHOD(DecodeRejectsEmbeddedNulCharactersInPaths)
        {
            std::wstring withMidNul = L"C:\\Docs\\Alpha";
            withMidNul.push_back(L'\0');
            withMidNul += L".pdf";
            const auto encodedMid = urpdf::EncodeActivationPayload({ { withMidNul } });
            Assert::IsFalse(urpdf::DecodeActivationPayload(encodedMid).has_value());

            std::wstring withTrailingNul = L"C:\\Docs\\Beta.pdf";
            withTrailingNul.push_back(L'\0');
            const auto encodedTrailing = urpdf::EncodeActivationPayload({ { withTrailingNul } });
            Assert::IsFalse(urpdf::DecodeActivationPayload(encodedTrailing).has_value());
        }

        TEST_METHOD(BuildActivationPipeNameDistinguishesScopesAndProducesValidPipePath)
        {
            const auto first = urpdf::BuildActivationPipeName(L"packaged:pkg-a");
            const auto second = urpdf::BuildActivationPipeName(L"packaged:pkg-b");
            const auto repeat = urpdf::BuildActivationPipeName(L"packaged:pkg-a");

            Assert::IsTrue(first.starts_with(L"\\\\.\\pipe\\urPDF.activation."));
            Assert::AreEqual(first, repeat);
            Assert::AreNotEqual(first, second);
            Assert::IsFalse(urpdf::CurrentActivationScopeKey().empty());
        }

        TEST_METHOD(ForwardReturnsNotFoundWhenNoServerIsListening)
        {
            const auto pipeName = UniqueTestPipeName(L"no-server");
            const auto result = urpdf::TryForwardActivation(
                pipeName,
                { { L"C:\\Docs\\MissingServer.pdf" } },
                std::chrono::milliseconds{ 250 });
            Assert::IsTrue(result == urpdf::ForwardActivationResult::NotFound);
        }

        TEST_METHOD(ServerDeliversRepeatedAndConcurrentActivationsAndPreventsDuplicatePrimary)
        {
            const auto pipeName = UniqueTestPipeName(L"repeated");
            std::mutex mutex;
            std::condition_variable cv;
            std::vector<urpdf::ActivationPayload> received;

            urpdf::ActivationServer server;
            Assert::IsTrue(server.TryStart(pipeName, [&](urpdf::ActivationPayload payload)
            {
                {
                    std::scoped_lock lock{ mutex };
                    received.push_back(std::move(payload));
                }
                cv.notify_all();
            }));
            Assert::IsTrue(server.IsRunning());

            // A second server cannot steal ownership of the same pipe name while the first is running.
            urpdf::ActivationServer duplicate;
            Assert::IsFalse(duplicate.TryStart(pipeName, [](urpdf::ActivationPayload) {}));
            Assert::IsFalse(duplicate.IsRunning());

            // Repeated sequential activations (including empty launch and Unicode multi-file).
            const std::vector<urpdf::ActivationPayload> sequential = {
                { { L"C:\\Docs\\First.pdf" } },
                { { L"C:\\Docs\\Second \u017ad\u017ab\u0142o.pdf" } },
                { {} },
                { { L"C:\\Docs\\ThirdA.pdf", L"C:\\Docs\\ThirdB.pdf" } },
            };
            for (auto const& payload : sequential)
            {
                const auto result = urpdf::TryForwardActivation(pipeName, payload, std::chrono::milliseconds{ 2000 });
                Assert::IsTrue(result == urpdf::ForwardActivationResult::Forwarded);
            }

            // Concurrent activations from multiple client threads.
            constexpr int ConcurrentClients = 6;
            std::vector<std::thread> clients;
            std::atomic<int> forwardedCount{ 0 };
            for (int i = 0; i < ConcurrentClients; ++i)
            {
                clients.emplace_back([&, i]
                {
                    urpdf::ActivationPayload payload{ { L"C:\\Docs\\Concurrent_" + std::to_wstring(i) + L".pdf" } };
                    if (urpdf::TryForwardActivation(pipeName, payload, std::chrono::milliseconds{ 3000 })
                        == urpdf::ForwardActivationResult::Forwarded)
                    {
                        forwardedCount.fetch_add(1, std::memory_order_relaxed);
                    }
                });
            }
            for (auto& client : clients) { client.join(); }
            Assert::AreEqual(ConcurrentClients, forwardedCount.load());

            const std::size_t expectedTotal = sequential.size() + ConcurrentClients;
            {
                std::unique_lock lock{ mutex };
                Assert::IsTrue(cv.wait_for(lock, std::chrono::seconds{ 3 }, [&]
                {
                    return received.size() == expectedTotal;
                }));
                for (std::size_t i = 0; i < sequential.size(); ++i)
                {
                    Assert::IsTrue(received[i] == sequential[i]);
                }
            }

            server.Stop();
            Assert::IsFalse(server.IsRunning());

            // Once the original server stops, a new server can cleanly claim the pipe name.
            Assert::IsTrue(duplicate.TryStart(pipeName, [](urpdf::ActivationPayload) {}));
            duplicate.Stop();
        }
    };
}
