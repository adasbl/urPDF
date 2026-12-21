#pragma once

// Generated
#include "GeneralSettingsPage.g.h"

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

    struct GeneralSettingsPage : GeneralSettingsPageT<GeneralSettingsPage>
    {
        GeneralSettingsPage();

        void OnNavigatedTo(xaml::Navigation::NavigationEventArgs const& args);
        void LoadSavedSettings();

        void DefaultPrintDialogSelection_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const& args);
        void WindowStartupModeSelection_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const& args);
        void OpenFilesInExistingWindowToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void AllowSelectingImagesToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);

    private:
        bool m_isInitializing{ true };
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct GeneralSettingsPage : GeneralSettingsPageT<GeneralSettingsPage, implementation::GeneralSettingsPage>
    {
    };
}
