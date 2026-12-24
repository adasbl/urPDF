#include "pch.h"

// Corresponding
#include "DefaultPdfViewerSettingsPage.xaml.h"

// Generated
#if __has_include("DefaultPdfViewerSettingsPage.g.cpp")
#include "DefaultPdfViewerSettingsPage.g.cpp"
#endif

// Project
#include "App.xaml.h"
#include "Settings/AppSettings.h"
#include "Settings/DefaultPdfViewer.h"

// Windows SDK / WinRT
#include <wil/resource.h>

namespace xaml       = winrt::Microsoft::UI::Xaml;
namespace controls   = xaml::Controls;
namespace foundation = winrt::Windows::Foundation;

namespace winrt::urPDF::implementation
{
    DefaultPdfViewerSettingsPage::DefaultPdfViewerSettingsPage()
    {
        InitializeComponent();
        m_isInitializing = false;
    }

    void DefaultPdfViewerSettingsPage::OnNavigatedTo(xaml::Navigation::NavigationEventArgs const&)
    {
        LoadSavedSettings();
    }

    void DefaultPdfViewerSettingsPage::LoadSavedSettings()
    {
        const bool wasInitializing = m_isInitializing;
        m_isInitializing = true;
        auto restoreInitializing = wil::scope_exit([this, wasInitializing]
        {
            m_isInitializing = wasInitializing;
        });

        auto settings = urpdf::AppSettings::Instance().Get();
        AskToSetDefaultPdfViewerToggle().IsOn(settings.askToSetAsDefaultPdfViewer);
        RefreshDefaultPdfViewerStatus();
    }

    void DefaultPdfViewerSettingsPage::RefreshDefaultPdfViewerStatus()
    {
        switch (urpdf::QueryDefaultPdfViewerStatus())
        {
        case urpdf::DefaultPdfViewerStatus::Default:
            DefaultPdfViewerCard().Description(L"urPDF is currently set as your default PDF viewer.");
            break;
        case urpdf::DefaultPdfViewerStatus::NotDefault:
            DefaultPdfViewerCard().Description(L"urPDF is not currently set as your default PDF viewer.");
            break;
        case urpdf::DefaultPdfViewerStatus::Unknown:
        default:
            DefaultPdfViewerCard().Description(L"Manage which app opens .pdf files in Windows Settings.");
            break;
        }
    }

    void DefaultPdfViewerSettingsPage::AskToSetDefaultPdfViewerToggle_Toggled(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        if (m_isInitializing) { return; }

        auto toggleSwitch = sender.as<controls::ToggleSwitch>();
        urpdf::AppSettings::Instance().SetAskToSetAsDefaultPdfViewer(toggleSwitch.IsOn());
        xaml::Application::Current().as<App>()->ApplySettingsToWindows();
    }

    winrt::fire_and_forget DefaultPdfViewerSettingsPage::OpenDefaultAppsButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        try
        {
            auto button = OpenDefaultAppsButton();
            button.IsEnabled(false);
            auto restoreButton = wil::scope_exit([button]() noexcept
            {
                try { button.IsEnabled(true); }
                catch (...) {}
            });

            const bool opened = co_await urpdf::OpenDefaultAppsSettingsAsync();
            if (!opened && IsLoaded())
            {
                DefaultPdfViewerCard().Description(L"Couldn't open Windows Settings. Open Settings > Apps > Default apps to set urPDF as your default PDF viewer.");
            }
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: failed to open Windows Default Apps settings.\n");
        }
    }
}
