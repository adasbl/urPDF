#include "pch.h"

// Corresponding
#include "AppearanceSettingsPage.xaml.h"

// Generated
#if __has_include("AppearanceSettingsPage.g.cpp")
#include "AppearanceSettingsPage.g.cpp"
#endif

// Project
#include "App.xaml.h"
#include "Settings/AppSettings.h"
#include "Settings/BackdropAvailability.h"

// Standard C++
#include <cstdint>

// Windows SDK / WinRT
#include <wil/resource.h>

namespace xaml       = winrt::Microsoft::UI::Xaml;
namespace controls   = xaml::Controls;
namespace foundation = winrt::Windows::Foundation;

namespace winrt::urPDF::implementation
{
    AppearanceSettingsPage::AppearanceSettingsPage()
    {
        InitializeComponent();
        m_isInitializing = false;
    }

    void AppearanceSettingsPage::OnNavigatedTo(xaml::Navigation::NavigationEventArgs const&)
    {
        LoadSavedSettings();
    }

    void AppearanceSettingsPage::LoadSavedSettings()
    {
        const bool wasInitializing = m_isInitializing;
        m_isInitializing = true;
        auto restoreInitializing = wil::scope_exit([this, wasInitializing]
        {
            m_isInitializing = wasInitializing;
        });

        auto settings = urpdf::AppSettings::Instance().Get();
        ThemeComboBox().SelectedIndex(static_cast<int32_t>(settings.theme));
        RefreshBackdropAvailability();
        UseWindowsAccentColorForTextSelectionToggle().IsOn(settings.useWindowsAccentColorForTextSelection);
    }

    void AppearanceSettingsPage::RefreshBackdropAvailability()
    {
        const bool wasInitializing = m_isInitializing;
        m_isInitializing = true;
        auto restoreInitializing = wil::scope_exit([this, wasInitializing]
        {
            m_isInitializing = wasInitializing;
        });

        const auto settings = urpdf::AppSettings::Instance().Get();
        const auto capabilities = xaml::Application::Current().as<App>()->QueryBackdropCapabilities();
        const auto resolved = urpdf::ResolveBackdrop(settings.backdrop, capabilities);

        TransparencyComboBox().IsEnabled(resolved.selectorEnabled);
        TransparencyComboBox().SelectedIndex(static_cast<int32_t>(resolved.effectiveBackdrop));
        TransparencyEffectCard().Description(winrt::hstring{ urpdf::BackdropDescriptionFor(resolved.availability) });
    }

    void AppearanceSettingsPage::ThemeSelection_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto comboBox = sender.as<controls::ComboBox>();
        if (auto selectedItem = comboBox.SelectedItem().try_as<controls::ComboBoxItem>())
        {
            winrt::hstring themeTag = winrt::unbox_value<winrt::hstring>(selectedItem.Tag());
            auto theme = urpdf::ParseAppTheme(themeTag);
            if (!theme) { return; }

            urpdf::AppSettings::Instance().SetTheme(*theme);
            xaml::Application::Current().as<App>()->ApplySettingsToWindows();
        }
    }

    void AppearanceSettingsPage::TransparencySelection_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const&)
    {
        if (m_isInitializing || !TransparencyComboBox().IsEnabled()) { return; }

        auto comboBox = sender.as<controls::ComboBox>();
        if (auto selectedItem = comboBox.SelectedItem().try_as<controls::ComboBoxItem>())
        {
            winrt::hstring transparencyTag = winrt::unbox_value<winrt::hstring>(selectedItem.Tag());
            auto backdrop = urpdf::ParseBackdrop(transparencyTag);
            if (!backdrop) { return; }

            urpdf::AppSettings::Instance().SetBackdrop(*backdrop);
            xaml::Application::Current().as<App>()->ApplySettingsToWindows();
        }
    }

    void AppearanceSettingsPage::UseWindowsAccentColorForTextSelectionToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto toggleSwitch = sender.as<controls::ToggleSwitch>();
        urpdf::AppSettings::Instance().SetUseWindowsAccentColorForTextSelection(toggleSwitch.IsOn());
        xaml::Application::Current().as<App>()->ApplySettingsToWindows();
    }
}
