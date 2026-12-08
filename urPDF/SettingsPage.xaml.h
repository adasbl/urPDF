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

        void RefreshDefaultPdfViewerStatus();
        void LoadSavedSettings();

        void BackButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void BackAccelerator_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void SettingsContent_Loaded(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void SettingsContent_PointerPressed(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void SettingsBreadcrumbBar_ItemClicked(controls::BreadcrumbBar const& sender, controls::BreadcrumbBarItemClickedEventArgs const& args);
        void InnerSettingsFrame_Navigated(foundation::IInspectable const& sender, xaml::Navigation::NavigationEventArgs const& args);

        winrt::event_token ThemeChanged(foundation::EventHandler<winrt::hstring> const& handler);
        void ThemeChanged(winrt::event_token const& token) noexcept;

        winrt::event_token BackdropChanged(foundation::EventHandler<winrt::hstring> const& handler);
        void BackdropChanged(winrt::event_token const& token) noexcept;

        winrt::event_token TextSelectionColorChanged(foundation::EventHandler<bool> const& handler);
        winrt::event_token ImageSelectionChanged(foundation::EventHandler<bool> const& handler);
        void TextSelectionColorChanged(winrt::event_token const& token) noexcept;
        void ImageSelectionChanged(winrt::event_token const& token) noexcept;

        winrt::event_token BackRequested(foundation::EventHandler<foundation::IInspectable> const& handler);
        void BackRequested(winrt::event_token const& token) noexcept;

    private:
        void NavigateToCategory(urpdf::SettingsCategory category);
        void NavigateBackOrClose();
        void UpdateBreadcrumbBar();

        foundation::IInspectable m_hostContext{ nullptr };
        std::optional<urpdf::SettingsCategory> m_currentCategory;

        winrt::event<foundation::EventHandler<winrt::hstring>> m_themeChangedEvent;
        winrt::event<foundation::EventHandler<winrt::hstring>> m_backdropChangedEvent;
        winrt::event<foundation::EventHandler<bool>> m_textSelectionColorChangedEvent;
        winrt::event<foundation::EventHandler<bool>> m_imageSelectionChangedEvent;
        winrt::event<foundation::EventHandler<foundation::IInspectable>> m_backRequestedEvent;
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct SettingsPage : SettingsPageT<SettingsPage, implementation::SettingsPage>
    {
    };
}
