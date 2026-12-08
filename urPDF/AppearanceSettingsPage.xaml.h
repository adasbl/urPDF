#pragma once

// Generated
#include "AppearanceSettingsPage.g.h"

// Project
#include "Settings/SettingsHostContext.h"

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Navigation.h>

namespace winrt::urPDF::implementation
{
    namespace xaml       = winrt::Microsoft::UI::Xaml;
    namespace controls   = xaml::Controls;
    namespace foundation = winrt::Windows::Foundation;

    struct AppearanceSettingsPage : AppearanceSettingsPageT<AppearanceSettingsPage>
    {
        AppearanceSettingsPage();

        void OnNavigatedTo(xaml::Navigation::NavigationEventArgs const& args);
        void LoadSavedSettings();

        void ThemeSelection_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const& args);
        void TransparencySelection_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const& args);
        void UseWindowsAccentColorForTextSelectionToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);

    private:
        bool m_isInitializing{ true };
        winrt::com_ptr<urpdf::ISettingsHostContext> m_host;
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct AppearanceSettingsPage : AppearanceSettingsPageT<AppearanceSettingsPage, implementation::AppearanceSettingsPage>
    {
    };
}
