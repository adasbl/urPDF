#pragma once

// Generated
#include "DefaultPdfViewerSettingsPage.g.h"

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Navigation.h>

namespace winrt::urPDF::implementation
{
    namespace xaml       = winrt::Microsoft::UI::Xaml;
    namespace foundation = winrt::Windows::Foundation;

    struct DefaultPdfViewerSettingsPage : DefaultPdfViewerSettingsPageT<DefaultPdfViewerSettingsPage>
    {
        DefaultPdfViewerSettingsPage();

        void OnNavigatedTo(xaml::Navigation::NavigationEventArgs const& args);
        void LoadSavedSettings();
        void RefreshDefaultPdfViewerStatus();

        void AskToSetDefaultPdfViewerToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        winrt::fire_and_forget OpenDefaultAppsButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);

    private:
        bool m_isInitializing{ true };
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct DefaultPdfViewerSettingsPage : DefaultPdfViewerSettingsPageT<DefaultPdfViewerSettingsPage, implementation::DefaultPdfViewerSettingsPage>
    {
    };
}
