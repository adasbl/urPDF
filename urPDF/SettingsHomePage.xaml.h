#pragma once

// Generated
#include "SettingsHomePage.g.h"

// Project
#include "Settings/SettingsHostContext.h"

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Microsoft.UI.Xaml.Navigation.h>

namespace winrt::urPDF::implementation
{
    struct SettingsHomePage : SettingsHomePageT<SettingsHomePage>
    {
        SettingsHomePage();

        void OnNavigatedTo(winrt::Microsoft::UI::Xaml::Navigation::NavigationEventArgs const& args);

    private:
        void PopulateCategories();

        winrt::com_ptr<urpdf::ISettingsHostContext> m_host;
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct SettingsHomePage : SettingsHomePageT<SettingsHomePage, implementation::SettingsHomePage>
    {
    };
}
