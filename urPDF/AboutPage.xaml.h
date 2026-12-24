#pragma once

// Generated
#include "AboutPage.g.h"

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Navigation.h>

namespace winrt::urPDF::implementation
{
    namespace xaml       = winrt::Microsoft::UI::Xaml;
    namespace foundation = winrt::Windows::Foundation;

    struct AboutPage : AboutPageT<AboutPage>
    {
        AboutPage()
        {
            // Xaml objects should not call InitializeComponent during construction.
            // See https://github.com/microsoft/cppwinrt/tree/master/nuget#initializecomponent
        }

        void VersionText_Loaded(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
        {
            VersionText().Text(L"Version " URPDF_APP_VERSION);
        }

        void UseSettingsLayout();
        void OnNavigatedTo(xaml::Navigation::NavigationEventArgs const& args);
        void BackButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);

        winrt::event_token BackRequested(foundation::EventHandler<foundation::IInspectable> const& handler);
        void BackRequested(winrt::event_token const& token) noexcept;

    private:
        winrt::event<foundation::EventHandler<foundation::IInspectable>> m_backRequestedEvent;
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct AboutPage : AboutPageT<AboutPage, implementation::AboutPage>
    {
    };
}
