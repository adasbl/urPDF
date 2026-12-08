#include "pch.h"

// Corresponding
#include "GeneralSettingsPage.xaml.h"

// Generated
#if __has_include("GeneralSettingsPage.g.cpp")
#include "GeneralSettingsPage.g.cpp"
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
    GeneralSettingsPage::GeneralSettingsPage()
    {
        InitializeComponent();
        LoadSavedSettings();
        m_isInitializing = false;
    }

    void GeneralSettingsPage::OnNavigatedTo(xaml::Navigation::NavigationEventArgs const& args)
    {
        if (auto host = args.Parameter().try_as<urpdf::ISettingsHostContext>())
        {
            m_host = host;
        }
        LoadSavedSettings();
    }

    void GeneralSettingsPage::LoadSavedSettings()
    {
        const bool wasInitializing = m_isInitializing;
        m_isInitializing = true;
        auto restoreInitializing = wil::scope_exit([this, wasInitializing]
        {
            m_isInitializing = wasInitializing;
        });

        auto settings = urpdf::AppSettings::Instance().Get();
        WindowStartupModeComboBox().SelectedIndex(static_cast<int32_t>(settings.windowStartupMode));
        OpenFilesInExistingWindowToggle().IsOn(settings.openFilesInExistingWindow);
        AllowSelectingImagesToggle().IsOn(settings.allowSelectingImages);
    }

    void GeneralSettingsPage::WindowStartupModeSelection_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto comboBox = sender.as<controls::ComboBox>();
        if (auto selectedItem = comboBox.SelectedItem().try_as<controls::ComboBoxItem>())
        {
            auto modeTag = winrt::unbox_value<winrt::hstring>(selectedItem.Tag());
            auto mode = urpdf::ParseWindowStartupMode(modeTag);
            if (!mode) { return; }

            urpdf::AppSettings::Instance().SetWindowStartupMode(*mode);
        }
    }

    void GeneralSettingsPage::OpenFilesInExistingWindowToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto toggleSwitch = sender.as<controls::ToggleSwitch>();
        urpdf::AppSettings::Instance().SetOpenFilesInExistingWindow(toggleSwitch.IsOn());
    }

    void GeneralSettingsPage::AllowSelectingImagesToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto toggleSwitch = sender.as<controls::ToggleSwitch>();
        const bool enabled = toggleSwitch.IsOn();
        urpdf::AppSettings::Instance().SetAllowSelectingImages(enabled);
        if (m_host)
        {
            m_host->NotifyImageSelectionChanged(enabled);
        }
    }
}
