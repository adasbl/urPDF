#include "SettingsNavigation.h"

#include <array>

namespace urpdf
{
    namespace
    {
        // Ordered by SettingsCategory value.
        constexpr auto kSettingsCategories = std::to_array<SettingsCategoryInfo>({
            {
                SettingsCategory::Appearance,
                L"Appearance",
                L"Theme, transparency effect, and text selection highlight",
                L"\uE790"
            },
            {
                SettingsCategory::General,
                L"General",
                L"Window startup state, file opening, and image selection",
                L"\uE713"
            },
            {
                SettingsCategory::DefaultPdfViewer,
                L"Default PDF viewer",
                L"File association status and startup prompt",
                L"\uE8A5"
            },
            {
                SettingsCategory::Updates,
                L"Updates",
                L"App version and update checks",
                L"\uE895"
            },
            {
                SettingsCategory::About,
                L"About",
                L"App information, feedback, and licenses",
                L"\uE946"
            }
        });
    }

    std::span<SettingsCategoryInfo const> AllSettingsCategories() noexcept
    {
        return kSettingsCategories;
    }

    SettingsCategoryInfo const& SettingsCategoryInfoFor(SettingsCategory category) noexcept
    {
        const auto index = static_cast<std::size_t>(category);
        return kSettingsCategories[index < kSettingsCategories.size() ? index : 0];
    }

    std::vector<std::wstring_view> SettingsBreadcrumbTrailFor(std::optional<SettingsCategory> currentCategory)
    {
        std::vector<std::wstring_view> trail{ kSettingsRootTitle };
        if (currentCategory)
        {
            trail.push_back(SettingsCategoryInfoFor(*currentCategory).title);
        }
        return trail;
    }
}
