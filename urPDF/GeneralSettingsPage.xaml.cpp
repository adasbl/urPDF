#include "pch.h"

// Corresponding
#include "GeneralSettingsPage.xaml.h"

// Generated
#if __has_include("GeneralSettingsPage.g.cpp")
#include "GeneralSettingsPage.g.cpp"
#endif

// Project
#include "App.xaml.h"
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
        m_isInitializing = false;
    }

    void GeneralSettingsPage::OnNavigatedTo(xaml::Navigation::NavigationEventArgs const&)
    {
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
        DefaultPrintDialogComboBox().SelectedIndex(static_cast<int32_t>(settings.defaultPrintDialog));
        WindowStartupModeComboBox().SelectedIndex(static_cast<int32_t>(settings.windowStartupMode));
        OpenFilesInExistingWindowToggle().IsOn(settings.openFilesInExistingWindow);
        AllowSelectingImagesToggle().IsOn(settings.allowSelectingImages);
    }

    void GeneralSettingsPage::DefaultPrintDialogSelection_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto comboBox = sender.as<controls::ComboBox>();
        if (auto selectedItem = comboBox.SelectedItem().try_as<controls::ComboBoxItem>())
        {
            auto modeTag = winrt::unbox_value<winrt::hstring>(selectedItem.Tag());
            auto mode = urpdf::ParseDefaultPrintDialog(modeTag);
            if (!mode) { return; }

            urpdf::AppSettings::Instance().SetDefaultPrintDialog(*mode);
            xaml::Application::Current().as<App>()->ApplySettingsToWindows();
        }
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
            xaml::Application::Current().as<App>()->ApplySettingsToWindows();
        }
    }

    void GeneralSettingsPage::OpenFilesInExistingWindowToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto toggleSwitch = sender.as<controls::ToggleSwitch>();
        urpdf::AppSettings::Instance().SetOpenFilesInExistingWindow(toggleSwitch.IsOn());
        xaml::Application::Current().as<App>()->ApplySettingsToWindows();
    }

    void GeneralSettingsPage::AllowSelectingImagesToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto toggleSwitch = sender.as<controls::ToggleSwitch>();
        urpdf::AppSettings::Instance().SetAllowSelectingImages(toggleSwitch.IsOn());
        xaml::Application::Current().as<App>()->ApplySettingsToWindows();
    }
}
