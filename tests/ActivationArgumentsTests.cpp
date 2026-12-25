#include "CppUnitTest.h"
#include "Startup/ActivationArguments.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    TEST_CLASS(ActivationArgumentsTests)
    {
    public:
        TEST_METHOD(EmptyAndWhitespaceArgumentsReturnNoDocument)
        {
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"").has_value());
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"   \t  ").has_value());
        }

        TEST_METHOD(ExecutableOnlyArgumentsReturnNoDocument)
        {
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"urPDF.exe").has_value());
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"\"C:\\Program Files\\urPDF\\urPDF.EXE\"").has_value());
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"\"C:\\Program Files\\urPDF\\urPDF.exe\"   ").has_value());
        }

        TEST_METHOD(UnpackagedLaunchExtractsQuotedPathWithSpacesAndUnicode)
        {
            const auto path = urpdf::DocumentPathFromLaunchArguments(
                L"\"C:\\Program Files\\urPDF\\urPDF.exe\" \"C:\\Dokumenty\\Dokument \u017ad\u017ab\u0142o \u0105\u0119 2.pdf\"");
            Assert::IsTrue(path.has_value());
            Assert::AreEqual(std::wstring{ L"C:\\Dokumenty\\Dokument \u017ad\u017ab\u0142o \u0105\u0119 2.pdf" }, *path);
        }

        TEST_METHOD(PackagedLaunchExtractsPathWithoutExecutablePrefix)
        {
            const auto unquoted = urpdf::DocumentPathFromLaunchArguments(L"C:\\Docs\\Alpha.pdf");
            Assert::IsTrue(unquoted.has_value());
            Assert::AreEqual(std::wstring{ L"C:\\Docs\\Alpha.pdf" }, *unquoted);

            const auto quoted = urpdf::DocumentPathFromLaunchArguments(L"\"C:\\My Docs\\Beta 1.pdf\"");
            Assert::IsTrue(quoted.has_value());
            Assert::AreEqual(std::wstring{ L"C:\\My Docs\\Beta 1.pdf" }, *quoted);
        }

        TEST_METHOD(LaunchArgumentsNormalizePathSegmentsAndSlashes)
        {
            const auto normalized = urpdf::DocumentPathFromLaunchArguments(
                L"\"C:\\App\\urPDF.exe\" \"C:/Docs/sub/../Alpha.pdf\"");
            Assert::IsTrue(normalized.has_value());
            Assert::AreEqual(std::wstring{ L"C:\\Docs\\Alpha.pdf" }, *normalized);
        }

        TEST_METHOD(LaunchArgumentsAcceptUncPathsAndIgnoreExtraArguments)
        {
            const auto unc = urpdf::DocumentPathFromLaunchArguments(
                L"\"C:\\App\\urPDF.exe\" \"\\\\server\\share\\Docs\\Manual.pdf\" \"C:\\Other\\Ignored.pdf\"");
            Assert::IsTrue(unc.has_value());
            Assert::AreEqual(std::wstring{ L"\\\\server\\share\\Docs\\Manual.pdf" }, *unc);
        }

        TEST_METHOD(LaunchArgumentsRejectRelativePathsAndFlags)
        {
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"relative.pdf").has_value());
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"sub\\relative.pdf").has_value());
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"\"C:\\App\\urPDF.exe\" relative.pdf").has_value());
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"\"C:\\App\\urPDF.exe\" .\\relative.pdf").has_value());
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"\"C:\\App\\urPDF.exe\" ..\\relative.pdf").has_value());
            Assert::IsFalse(urpdf::DocumentPathFromLaunchArguments(L"--export-settings \"C:\\Docs\\out.json\"").has_value());
        }

        TEST_METHOD(HasRelativeDocumentPathHandlesMissingOrEmptyArguments)
        {
            Assert::IsFalse(urpdf::HasRelativeDocumentPathArgument(0, nullptr));
            Assert::IsFalse(urpdf::HasRelativeDocumentPathArgument(2, nullptr));

            std::array<wchar_t const*, 1> exeOnly{ L"urPDF.exe" };
            Assert::IsFalse(urpdf::HasRelativeDocumentPathArgument(static_cast<int>(exeOnly.size()), exeOnly.data()));

            std::array<wchar_t const*, 2> nullArg{ L"urPDF.exe", nullptr };
            Assert::IsFalse(urpdf::HasRelativeDocumentPathArgument(static_cast<int>(nullArg.size()), nullArg.data()));

            std::array<wchar_t const*, 2> emptyArg{ L"urPDF.exe", L"" };
            Assert::IsFalse(urpdf::HasRelativeDocumentPathArgument(static_cast<int>(emptyArg.size()), emptyArg.data()));
        }

        TEST_METHOD(HasRelativeDocumentPathDistinguishesRelativeFromAbsolutePaths)
        {
            for (wchar_t const* relativePath : { L"file.pdf", L"sub\\file.pdf", L".\\file.pdf", L"..\\file.pdf" })
            {
                std::array<wchar_t const*, 2> argv{ L"urPDF.exe", relativePath };
                Assert::IsTrue(urpdf::HasRelativeDocumentPathArgument(static_cast<int>(argv.size()), argv.data()));
            }

            for (wchar_t const* absolutePath : { L"C:\\Docs\\file.pdf", L"C:/Docs/file.pdf", L"\\\\server\\share\\file.pdf" })
            {
                std::array<wchar_t const*, 2> argv{ L"urPDF.exe", absolutePath };
                Assert::IsFalse(urpdf::HasRelativeDocumentPathArgument(static_cast<int>(argv.size()), argv.data()));
            }
        }

        TEST_METHOD(QuoteCommandLineArgumentRoundTripsThroughCommandLineToArgvW)
        {
            const std::vector<std::wstring> cases = {
                L"",
                L"C:\\Docs\\Alpha.pdf",
                L"C:\\Folder With Spaces\\Report.pdf",
                L"C:\\TrailingBackslash\\",
                L"C:\\DoubleBackslash\\\\",
                L"a\"b",
                L"a\\\"b",
                L"a\\\\\"b\\",
                L"C:\\Docs\\a.pdf\" --export-settings \"C:\\evil.json",
                L"--export-settings",
                L"\\\\server\\share\\Docs\\Manual.pdf",
                L"C:\\Dokumenty\\Dokument \u017ad\u017ab\u0142o \u0105\u0119.pdf",
            };

            struct LocalFreeDeleter
            {
                void operator()(LPWSTR* ptr) const noexcept { if (ptr) { ::LocalFree(ptr); } }
            };

            for (auto const& expected : cases)
            {
                const std::wstring commandLine = L"\"C:\\App\\urPDF.exe\" " + urpdf::QuoteCommandLineArgument(expected);
                int argc = 0;
                std::unique_ptr<LPWSTR, LocalFreeDeleter> argv{ ::CommandLineToArgvW(commandLine.c_str(), &argc) };
                Assert::IsTrue(argv != nullptr, expected.c_str());
                Assert::AreEqual(2, argc, expected.c_str());
                Assert::AreEqual(expected, std::wstring{ argv.get()[1] }, expected.c_str());
            }
        }

        TEST_METHOD(BuildRelaunchCommandLinesBatchesPathsBehindEndOfOptionsSeparator)
        {
            const std::vector<std::wstring> paths = {
                L"--export-settings",
                L"C:\\Docs\\Report \"1\"\\",
                L"C:\\Docs\\Beta.pdf",
            };

            const auto commands = urpdf::BuildRelaunchCommandLines(L"C:\\Program Files\\urPDF\\urPDF.exe", paths);
            Assert::AreEqual(std::size_t{ 1 }, commands.size());

            struct LocalFreeDeleter
            {
                void operator()(LPWSTR* ptr) const noexcept { if (ptr) { ::LocalFree(ptr); } }
            };
            int argc = 0;
            std::unique_ptr<LPWSTR, LocalFreeDeleter> argv{ ::CommandLineToArgvW(commands[0].c_str(), &argc) };
            Assert::IsTrue(argv != nullptr);
            Assert::AreEqual(5, argc);
            Assert::AreEqual(std::wstring{ L"C:\\Program Files\\urPDF\\urPDF.exe" }, std::wstring{ argv.get()[0] });
            Assert::AreEqual(std::wstring{ L"--" }, std::wstring{ argv.get()[1] });
            Assert::AreEqual(paths[0], std::wstring{ argv.get()[2] });
            Assert::AreEqual(paths[1], std::wstring{ argv.get()[3] });
            Assert::AreEqual(paths[2], std::wstring{ argv.get()[4] });
        }

        TEST_METHOD(BuildRelaunchCommandLinesBoundsLengthProcessCountNulPathsAndEmptyLaunches)
        {
            const std::wstring exe = L"C:\\urPDF.exe";

            // Empty launches coalesce to a single executable-only command line.
            const auto emptyOnly = urpdf::BuildRelaunchCommandLines(exe, {}, true);
            Assert::AreEqual(std::size_t{ 1 }, emptyOnly.size());
            Assert::AreEqual(std::wstring{ L"\"C:\\urPDF.exe\"" }, emptyOnly[0]);

            // Embedded NUL and empty paths are skipped.
            std::wstring withNul = L"C:\\a";
            withNul.push_back(L'\0');
            withNul += L".pdf";
            const std::vector<std::wstring> filtered = { L"", withNul, L"C:\\ok.pdf" };
            const auto filteredCommands = urpdf::BuildRelaunchCommandLines(exe, filtered, true);
            Assert::AreEqual(std::size_t{ 1 }, filteredCommands.size());
            Assert::IsTrue(filteredCommands[0].find(L"ok.pdf") != std::wstring::npos);

            // Command-line length limit splits batches and maxProcessCount caps total launches.
            std::vector<std::wstring> manyPaths;
            for (int i = 0; i < 20; ++i)
            {
                manyPaths.push_back(L"C:\\Docs\\File_" + std::to_wstring(i) + L".pdf");
            }
            const auto bounded = urpdf::BuildRelaunchCommandLines(exe, manyPaths, false, 64, 3);
            Assert::AreEqual(std::size_t{ 3 }, bounded.size());
            for (auto const& command : bounded)
            {
                Assert::IsTrue(command.size() < 64);
            }
        }

        TEST_METHOD(CommandLineCommandNameStopsAtEndOfOptionsSeparator)
        {
            Assert::IsFalse(urpdf::CommandLineCommandName(0, nullptr).has_value());
            Assert::IsFalse(urpdf::CommandLineCommandName(2, nullptr).has_value());

            std::array<wchar_t const*, 2> nullArg{ L"urPDF.exe", nullptr };
            Assert::IsFalse(urpdf::CommandLineCommandName(static_cast<int>(nullArg.size()), nullArg.data()).has_value());

            std::array<wchar_t const*, 3> exportCmd{ L"urPDF.exe", L"--export-settings", L"C:\\out.json" };
            const auto matched = urpdf::CommandLineCommandName(static_cast<int>(exportCmd.size()), exportCmd.data());
            Assert::IsTrue(matched.has_value());
            Assert::IsTrue(*matched == L"--export-settings");

            std::array<wchar_t const*, 4> separated{ L"urPDF.exe", L"--", L"--export-settings", L"C:\\out.json" };
            Assert::IsFalse(urpdf::CommandLineCommandName(static_cast<int>(separated.size()), separated.data()).has_value());
        }

        TEST_METHOD(DocumentPathArgumentsParsesMultiplePathsAfterEndOfOptionsAndSkipsEmpty)
        {
            Assert::IsTrue(urpdf::DocumentPathArguments(0, nullptr).empty());
            Assert::IsTrue(urpdf::DocumentPathArguments(2, nullptr).empty());

            std::array<wchar_t const*, 6> separated{
                L"urPDF.exe", L"--", L"", nullptr, L"C:\\Docs\\One.pdf", L"C:\\Docs\\Two.pdf"
            };
            const auto paths = urpdf::DocumentPathArguments(static_cast<int>(separated.size()), separated.data());
            Assert::AreEqual(std::size_t{ 2 }, paths.size());
            Assert::AreEqual(std::wstring{ L"C:\\Docs\\One.pdf" }, paths[0]);
            Assert::AreEqual(std::wstring{ L"C:\\Docs\\Two.pdf" }, paths[1]);

            // Relative paths are resolved against the current working directory.
            std::array<wchar_t const*, 3> relative{ L"urPDF.exe", L"--", L"relative.pdf" };
            const auto resolved = urpdf::DocumentPathArguments(static_cast<int>(relative.size()), relative.data());
            Assert::AreEqual(std::size_t{ 1 }, resolved.size());
            Assert::IsTrue(resolved[0].ends_with(L"relative.pdf"));
            Assert::IsTrue(resolved[0].size() > std::wstring_view{ L"relative.pdf" }.size());
        }
    };
}
