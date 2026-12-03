#include "CppUnitTest.h"
#include "Startup/ActivationArguments.h"

#include <array>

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
    };
}
