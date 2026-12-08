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
        Updates
    };

    inline constexpr std::size_t kSettingsCategoryCount = 4;

    struct SettingsCategoryInfo
    {
        SettingsCategory category;
        std::wstring_view key;
        std::wstring_view title;
        std::wstring_view description;
        std::wstring_view iconGlyph;
    };

    struct SettingsBreadcrumbItem
    {
        std::wstring_view title;
        std::optional<SettingsCategory> category;

        bool operator==(SettingsBreadcrumbItem const&) const = default;
    };

    enum class SettingsBackAction
    {
        NavigateToHome,
        CloseSettings
    };

    inline constexpr std::wstring_view kSettingsRootTitle = L"Settings";

    std::span<SettingsCategoryInfo const> AllSettingsCategories() noexcept;
    SettingsCategoryInfo const& SettingsCategoryInfoFor(SettingsCategory category) noexcept;
    std::optional<SettingsCategory> ParseSettingsCategory(std::wstring_view key) noexcept;

    std::vector<SettingsBreadcrumbItem> SettingsBreadcrumbTrailFor(std::optional<SettingsCategory> currentCategory);
    SettingsBackAction SettingsBackActionFor(bool innerFrameCanGoBack) noexcept;
    bool ShouldNavigateHomeOnBreadcrumbClick(std::size_t clickedIndex, std::optional<SettingsCategory> currentCategory) noexcept;
}
