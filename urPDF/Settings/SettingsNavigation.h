#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace urpdf
{
    enum class SettingsCategory : std::size_t
    {
        Appearance = 0,
        General,
        DefaultPdfViewer,
        Updates,
        About
    };

    struct SettingsCategoryInfo
    {
        SettingsCategory category;
        std::wstring_view title;
        std::wstring_view description;
        std::wstring_view iconGlyph;
    };

    inline constexpr std::wstring_view kSettingsRootTitle = L"Settings";

    std::span<SettingsCategoryInfo const> AllSettingsCategories() noexcept;
    SettingsCategoryInfo const& SettingsCategoryInfoFor(SettingsCategory category) noexcept;

    std::vector<std::wstring_view> SettingsBreadcrumbTrailFor(std::optional<SettingsCategory> currentCategory);
}
