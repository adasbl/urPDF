#pragma once

// Generated
#include "SettingsHomePage.g.h"

// Windows SDK / WinRT
#include <winrt/base.h>

namespace winrt::urPDF::implementation
{
    struct SettingsHomePage : SettingsHomePageT<SettingsHomePage>
    {
        SettingsHomePage();

    private:
        void PopulateCategories();
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct SettingsHomePage : SettingsHomePageT<SettingsHomePage, implementation::SettingsHomePage>
    {
    };
}
