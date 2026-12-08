#include "SettingsNavigation.h"

#include <array>

namespace urpdf
{
    namespace
    {
        inline constexpr std::array<SettingsCategoryInfo, kSettingsCategoryCount> kSettingsCategories{ {
            {
                SettingsCategory::Appearance,
                L"Appearance",
                L"Appearance",
                L"Theme, transparency effect, and text selection highlight",
                L"\uE790"
            },
            {
                SettingsCategory::General,
                L"General",
                L"General",
                L"Window startup state, file opening, and image selection",
                L"\uE713"
            },
            {
                SettingsCategory::DefaultPdfViewer,
                L"DefaultPdfViewer",
                L"Default PDF viewer",
                L"File association status and startup prompt",
                L"\uE8A5"
            },
            {
                SettingsCategory::Updates,
                L"Updates",
                L"Updates",
                L"App version and update checks",
                L"\uE895"
            }
        } };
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

    std::optional<SettingsCategory> ParseSettingsCategory(std::wstring_view key) noexcept
    {
        for (auto const& info : kSettingsCategories)
        {
            if (info.key == key)
            {
                return info.category;
            }
        }
        return std::nullopt;
    }

    std::vector<SettingsBreadcrumbItem> SettingsBreadcrumbTrailFor(std::optional<SettingsCategory> currentCategory)
    {
        std::vector<SettingsBreadcrumbItem> trail;
        trail.reserve(currentCategory ? 2 : 1);
        trail.push_back({ kSettingsRootTitle, std::nullopt });
        if (currentCategory)
        {
            trail.push_back({ SettingsCategoryInfoFor(*currentCategory).title, currentCategory });
        }
        return trail;
    }

    SettingsBackAction SettingsBackActionFor(bool innerFrameCanGoBack) noexcept
    {
        return innerFrameCanGoBack
            ? SettingsBackAction::NavigateToHome
            : SettingsBackAction::CloseSettings;
    }

    bool ShouldNavigateHomeOnBreadcrumbClick(std::size_t clickedIndex, std::optional<SettingsCategory> currentCategory) noexcept
    {
        return clickedIndex == 0 && currentCategory.has_value();
    }
}
