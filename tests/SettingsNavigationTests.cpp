#include "CppUnitTest.h"
#include "Settings/SettingsNavigation.h"

#include <set>
#include <string_view>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    TEST_CLASS(SettingsNavigationTests)
    {
    public:
        TEST_METHOD(AllCategoriesHaveUniqueKeysNonEmptyMetadataAndRoundTripParsing)
        {
            const auto categories = urpdf::AllSettingsCategories();
            Assert::AreEqual(urpdf::kSettingsCategoryCount, categories.size());

            std::set<std::wstring_view> keys;
            for (auto const& info : categories)
            {
                Assert::IsFalse(info.key.empty());
                Assert::IsFalse(info.title.empty());
                Assert::IsFalse(info.description.empty());
                Assert::IsFalse(info.iconGlyph.empty());
                Assert::IsTrue(keys.insert(info.key).second);

                const auto parsed = urpdf::ParseSettingsCategory(info.key);
                Assert::IsTrue(parsed.has_value());
                Assert::IsTrue(*parsed == info.category);

                const auto& lookedUp = urpdf::SettingsCategoryInfoFor(info.category);
                Assert::AreEqual(info.key.data(), lookedUp.key.data());
                Assert::AreEqual(info.title.data(), lookedUp.title.data());
            }
        }

        TEST_METHOD(ParseSettingsCategoryRejectsUnknownOrEmptyKeys)
        {
            Assert::IsFalse(urpdf::ParseSettingsCategory(L"").has_value());
            Assert::IsFalse(urpdf::ParseSettingsCategory(L"appearance").has_value());
            Assert::IsFalse(urpdf::ParseSettingsCategory(L"UnknownCategory").has_value());
        }

        TEST_METHOD(BreadcrumbTrailContainsRootOnlyOnHome)
        {
            const auto trail = urpdf::SettingsBreadcrumbTrailFor(std::nullopt);
            Assert::AreEqual(std::size_t{ 1 }, trail.size());
            Assert::AreEqual(urpdf::kSettingsRootTitle.data(), trail[0].title.data());
            Assert::IsFalse(trail[0].category.has_value());
        }

        TEST_METHOD(BreadcrumbTrailAppendsCategoryTitleOnDetailPage)
        {
            for (auto const& info : urpdf::AllSettingsCategories())
            {
                const auto trail = urpdf::SettingsBreadcrumbTrailFor(info.category);
                Assert::AreEqual(std::size_t{ 2 }, trail.size());
                Assert::AreEqual(urpdf::kSettingsRootTitle.data(), trail[0].title.data());
                Assert::IsFalse(trail[0].category.has_value());
                Assert::AreEqual(info.title.data(), trail[1].title.data());
                Assert::IsTrue(trail[1].category.has_value());
                Assert::IsTrue(*trail[1].category == info.category);
            }
        }

        TEST_METHOD(BackActionUsesInnerFrameStackBeforeClosingSettings)
        {
            Assert::IsTrue(urpdf::SettingsBackActionFor(true) == urpdf::SettingsBackAction::NavigateToHome);
            Assert::IsTrue(urpdf::SettingsBackActionFor(false) == urpdf::SettingsBackAction::CloseSettings);
        }

        TEST_METHOD(BreadcrumbClickNavigatesHomeOnlyFromRootItemInsideCategory)
        {
            Assert::IsFalse(urpdf::ShouldNavigateHomeOnBreadcrumbClick(0, std::nullopt));
            Assert::IsFalse(urpdf::ShouldNavigateHomeOnBreadcrumbClick(1, std::nullopt));
            Assert::IsTrue(urpdf::ShouldNavigateHomeOnBreadcrumbClick(0, urpdf::SettingsCategory::Appearance));
            Assert::IsFalse(urpdf::ShouldNavigateHomeOnBreadcrumbClick(1, urpdf::SettingsCategory::Appearance));
            Assert::IsFalse(urpdf::ShouldNavigateHomeOnBreadcrumbClick(2, urpdf::SettingsCategory::Updates));
        }
    };
}
