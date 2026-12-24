#include "CppUnitTest.h"
#include "Settings/ReleaseVersion.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    TEST_CLASS(ReleaseVersionTests)
    {
    public:
        TEST_METHOD(BetaAcceptsNewerBetasAndGraduatesToStable)
        {
            urpdf::ReleaseSelection releases{ { 0, 4, 9 }, {} };
            Assert::IsTrue(releases.IncludeBeta());
            Assert::IsTrue(releases.Consider(L"v0.4.10", false, true));
            Assert::IsTrue(*releases.latest > releases.installed);
            Assert::IsFalse(releases.Consider(L"v0.4.9", false, true));
            Assert::IsTrue(releases.Consider(L"v1.0.0", false, false));
            Assert::IsFalse(releases.Consider(L"v0.9.9", false, true));
            Assert::IsTrue(releases.latest == urpdf::ParseVersion(L"1.0.0"));
        }

        TEST_METHOD(StableIgnoresDraftsAndPrereleases)
        {
            urpdf::ReleaseSelection releases{ { 1, 0, 0 }, {} };
            Assert::IsFalse(releases.IncludeBeta());
            Assert::IsFalse(releases.Consider(L"v2.0.0", false, true));
            Assert::IsFalse(releases.Consider(L"v1.1.0", true, false));
            Assert::IsTrue(releases.Consider(L"v1.0.0", false, false));
            Assert::IsTrue(*releases.latest == releases.installed);
            Assert::IsTrue(releases.Consider(L"v1.0.1", false, false));
        }

        TEST_METHOD(BetaSkipsDraftsAndAcceptsUnprefixedTags)
        {
            urpdf::ReleaseSelection releases{ { 0, 4, 2 }, {} };
            Assert::IsFalse(releases.Consider(L"v0.9.0", true, true));
            Assert::IsFalse(releases.Consider(L"invalid", false, true));
            Assert::IsFalse(releases.latest.has_value());
            Assert::IsTrue(releases.Consider(L"0.4.3", false, true));
            Assert::IsTrue(releases.latest == urpdf::ParseVersion(L"v0.4.3"));
        }

        TEST_METHOD(AcceptsVersionComponentBoundaries)
        {
            Assert::IsTrue(urpdf::ParseVersion(L"0.0.0") == urpdf::ReleaseVersion{ 0, 0, 0 });
            Assert::IsTrue(urpdf::ParseVersion(L"v65535.65535.65535") == urpdf::ReleaseVersion{ 65535, 65535, 65535 });
        }

        TEST_METHOD(RejectsMalformedAndOutOfRangeTags)
        {
            for (auto tag : { L"", L"v", L"1.2", L"1..3", L"1.2.3.4", L"1.2.3/path", L"v65536.0.0", L"v0.03.1" })
            {
                Assert::IsFalse(urpdf::ParseVersion(tag).has_value(), tag);
            }
        }
    };
}
