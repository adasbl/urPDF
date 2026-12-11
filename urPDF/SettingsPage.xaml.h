#pragma once

// Generated
#include "SettingsPage.g.h"

// Project
#include "Settings/SettingsNavigation.h"

// Standard C++
#include <optional>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Navigation.h>

namespace winrt::urPDF::implementation
{
    namespace xaml       = winrt::Microsoft::UI::Xaml;
    namespace controls   = xaml::Controls;
    namespace foundation = winrt::Windows::Foundation;

    struct SettingsPage : SettingsPageT<SettingsPage>
    {
        SettingsPage();

        static void NavigateToCategory(controls::Frame const& frame, urpdf::SettingsCategory category);

        void RefreshBackdropAvailability();
        void RefreshDefaultPdfViewerStatus();
        void LoadSavedSettings();

        void BackButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void BackAccelerator_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void SettingsContent_Loaded(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void SettingsContent_PointerPressed(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void SettingsBreadcrumbBar_ItemClicked(controls::BreadcrumbBar const& sender, controls::BreadcrumbBarItemClickedEventArgs const& args);
        void InnerSettingsFrame_Navigated(foundation::IInspectable const& sender, xaml::Navigation::NavigationEventArgs const& args);

        winrt::event_token BackRequested(foundation::EventHandler<foundation::IInspectable> const& handler);
        void BackRequested(winrt::event_token const& token) noexcept;

    private:
        void NavigateBackOrClose();
        void UpdateBreadcrumbBar();

        std::optional<urpdf::SettingsCategory> m_currentCategory;

        winrt::event<foundation::EventHandler<foundation::IInspectable>> m_backRequestedEvent;
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct SettingsPage : SettingsPageT<SettingsPage, implementation::SettingsPage>
    {
    };
}
