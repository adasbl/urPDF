#include "pch.h"

// Corresponding
#include "AppearanceSettingsPage.xaml.h"

// Generated
#if __has_include("AppearanceSettingsPage.g.cpp")
#include "AppearanceSettingsPage.g.cpp"
#endif

// Project
#include "Settings/AppSettings.h"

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
        LoadSavedSettings();
        m_isInitializing = false;
    }

    void AppearanceSettingsPage::OnNavigatedTo(xaml::Navigation::NavigationEventArgs const& args)
    {
        if (auto host = args.Parameter().try_as<urpdf::ISettingsHostContext>())
        {
            m_host = host;
        }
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
        TransparencyComboBox().SelectedIndex(static_cast<int32_t>(settings.backdrop));
        UseWindowsAccentColorForTextSelectionToggle().IsOn(settings.useWindowsAccentColorForTextSelection);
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
            if (m_host)
            {
                m_host->NotifyThemeChanged(themeTag);
            }
        }
    }

    void AppearanceSettingsPage::TransparencySelection_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto comboBox = sender.as<controls::ComboBox>();
        if (auto selectedItem = comboBox.SelectedItem().try_as<controls::ComboBoxItem>())
        {
            winrt::hstring transparencyTag = winrt::unbox_value<winrt::hstring>(selectedItem.Tag());
            auto backdrop = urpdf::ParseBackdrop(transparencyTag);
            if (!backdrop) { return; }

            urpdf::AppSettings::Instance().SetBackdrop(*backdrop);
            if (m_host)
            {
                m_host->NotifyBackdropChanged(transparencyTag);
            }
        }
    }

    void AppearanceSettingsPage::UseWindowsAccentColorForTextSelectionToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto toggleSwitch = sender.as<controls::ToggleSwitch>();
        const bool enabled = toggleSwitch.IsOn();
        urpdf::AppSettings::Instance().SetUseWindowsAccentColorForTextSelection(enabled);
        if (m_host)
        {
            m_host->NotifyTextSelectionColorChanged(enabled);
        }
    }
}
