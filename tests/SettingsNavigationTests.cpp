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
        TEST_METHOD(AllCategoriesHaveUniqueTitlesNonEmptyMetadataAndMatchingLookup)
        {
            const auto categories = urpdf::AllSettingsCategories();
            Assert::IsFalse(categories.empty());

            std::set<std::wstring_view> titles;
            for (std::size_t index = 0; index < categories.size(); ++index)
            {
                auto const& info = categories[index];
                Assert::AreEqual(index, static_cast<std::size_t>(info.category));
                Assert::IsFalse(info.title.empty());
                Assert::IsFalse(info.description.empty());
                Assert::IsFalse(info.iconGlyph.empty());
                Assert::IsTrue(titles.insert(info.title).second);

                Assert::IsTrue(&urpdf::SettingsCategoryInfoFor(info.category) == &info);
            }
        }

        TEST_METHOD(BreadcrumbTrailContainsRootOnlyOnHome)
        {
            const auto trail = urpdf::SettingsBreadcrumbTrailFor(std::nullopt);
            Assert::AreEqual(std::size_t{ 1 }, trail.size());
            Assert::IsTrue(trail[0] == urpdf::kSettingsRootTitle);
        }

        TEST_METHOD(BreadcrumbTrailAppendsCategoryTitleOnDetailPage)
        {
            for (auto const& info : urpdf::AllSettingsCategories())
            {
                const auto trail = urpdf::SettingsBreadcrumbTrailFor(info.category);
                Assert::AreEqual(std::size_t{ 2 }, trail.size());
                Assert::IsTrue(trail[0] == urpdf::kSettingsRootTitle);
                Assert::IsTrue(trail[1] == info.title);
            }
        }
    };
}
