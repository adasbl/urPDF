#include "pch.h"
#include "UpdatesSettingsPage.xaml.h"
#include "Settings/AppSettings.h"
#include "Settings/GitHubUpdates.h"
#include <shobjidl_core.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.Globalization.DateTimeFormatting.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Microsoft.UI.Xaml.Media.Animation.h>

#if __has_include("UpdatesSettingsPage.g.cpp")
#include "UpdatesSettingsPage.g.cpp"
#endif

namespace winrt::urPDF::implementation
{
    using namespace Windows::Services::Store;
    using namespace Windows::Foundation;
    using namespace Microsoft::UI::Xaml;

    namespace
    {
        hstring LastChecked()
        {
            using Windows::Globalization::DateTimeFormatting::DateTimeFormatter;
            auto ticks = ::urpdf::AppSettings::Instance().LastUpdateCheckTicks();
            if (!ticks) { return L"No checks yet."; }
            try
            {
                DateTime time{ clock::duration{ *ticks } };
                auto date = DateTimeFormatter::ShortDate();
                auto day = date.Format(time);
                if (day == date.Format(clock::now())) { day = L"today"; }
                return L"Last checked " + day + L" at " + DateTimeFormatter::ShortTime().Format(time);
            }
            catch (...) { return L"Last check time unavailable."; }
        }
    }

    UpdatesSettingsPage::UpdatesSettingsPage() : m_packaged(::urpdf::HasPackageIdentity())
    {
        InitializeComponent();
        VersionText().Text(L"urPDF " URPDF_APP_VERSION);
        if (m_packaged)
        {
            VersionCard().Description(L"Microsoft Store");
            StoreCard().Visibility(Visibility::Visible);
        }
        else
        {
            VersionCard().Description(std::wstring_view(URPDF_APP_VERSION).starts_with(L"0.")
                ? L"GitHub Releases \u00B7 Beta channel" : L"GitHub Releases \u00B7 Stable channel");
            StartupToggle().IsOn(::urpdf::AppSettings::Instance().Get().checkUpdatesAtStartup);
            StartupCard().Visibility(Visibility::Visible);
        }
        Show(Status::Idle, L"urPDF updates", LastChecked(), L"Check for updates");
    }

    void UpdatesSettingsPage::Header_SizeChanged(IInspectable const&, SizeChangedEventArgs const& args)
    {
        bool compact = args.NewSize().Width < 540;
        Controls::Grid::SetRow(ActionButton(), compact ? 1 : 0);
        Controls::Grid::SetColumn(ActionButton(), compact ? 1 : 2);
        ActionButton().Margin(Thickness{ 0, compact ? 12.0 : 0.0, 0, 0 });
        StatusIcon().Width(compact ? 54 : 74);
        StatusIcon().Height(compact ? 54 : 74);
        Headline().FontSize(compact ? 19 : 23);
    }

    void UpdatesSettingsPage::Startup_Toggled(IInspectable const&, RoutedEventArgs const&)
    {
        if (!m_packaged && IsLoaded())
        {
            ::urpdf::AppSettings::Instance().SetCheckUpdatesAtStartup(StartupToggle().IsOn());
        }
    }

    void UpdatesSettingsPage::Show(Status status, hstring const& title, hstring const& detail,
                                   hstring const& label, Action action)
    {
        m_action = action;
        Headline().Text(title);
        Detail().Text(detail);
        ActionButton().Content(box_value(label));
        ActionButton().IsEnabled(status != Status::Busy);
        auto animation = Resources().Lookup(box_value(L"SyncAnimation")).as<Media::Animation::Storyboard>();
        if (status == Status::Busy && Windows::UI::ViewManagement::UISettings().AnimationsEnabled())
        {
            animation.Begin();
        }
        else if (IsLoaded()) { animation.Stop(); }

        auto badge = [&](hstring const& glyph, Windows::UI::Color color)
        {
            BadgeIcon().Glyph(glyph);
            Badge().Background(Media::SolidColorBrush(color));
            Badge().Visibility(Visibility::Visible);
        };
        switch (status)
        {
        case Status::Current: badge(L"\uE73E", { 255, 117, 221, 135 }); break;
        case Status::Available: badge(L"\uE896", { 255, 121, 204, 255 }); break;
        case Status::Warning: badge(L"\uE7BA", { 255, 255, 206, 99 }); break;
        case Status::Store: badge(L"\uE8A7", { 255, 154, 216, 255 }); break;
        default: Badge().Visibility(Visibility::Collapsed); break;
        }
    }

    void UpdatesSettingsPage::ShowAvailable()
    {
        if (m_packaged)
        {
            Show(Status::Available, L"An update is available", L"Install the update through Microsoft Store.",
                 L"Update", Action::Install);
        }
        else
        {
            std::wstring_view version{ m_tag };
            if (version.starts_with(L'v')) { version.remove_prefix(1); }
            Show(Status::Available, L"urPDF " + hstring(version) + L" is available",
                 L"Get the new version from GitHub Releases.", L"Download", Action::Download);
        }
    }

    IAsyncAction UpdatesSettingsPage::OpenStore()
    {
        bool opened = false;
        try
        {
            opened = co_await Windows::System::Launcher::LaunchUriAsync(Uri(L"ms-windows-store://downloadsandupdates"));
        }
        catch (...) {}
        if (!IsLoaded()) { co_return; }
        if (opened)
        {
            Show(Status::Store, L"Continue in Microsoft Store", L"Check for updates on the Downloads page.",
                 L"Open Microsoft Store", Action::OpenStore);
        }
        else
        {
            Show(Status::Warning, L"Couldn't open Microsoft Store", L"Please try again later.", L"Try again");
        }
    }

    IAsyncAction UpdatesSettingsPage::Check()
    {
        Show(Status::Busy, L"Checking for updates\u2026", m_packaged ? L"Contacting Microsoft Store\u2026"
            : L"Contacting GitHub Releases\u2026", L"Checking\u2026");
        if (m_packaged)
        {
            auto hwnd = ::GetActiveWindow();
            if (!hwnd) { throw hresult_error(E_FAIL); }
            m_store = StoreContext::GetDefault();
            check_hresult(m_store.as<::IInitializeWithWindow>()->Initialize(hwnd));
            auto product = co_await m_store.GetStoreProductForCurrentAppAsync();
            if (!IsLoaded()) { co_return; }
            if (!product.Product()) { throw hresult_error(E_FAIL); }
            m_updates = co_await m_store.GetAppAndOptionalStorePackageUpdatesAsync();
        }
        else { m_tag = co_await ::urpdf::CheckGitHubUpdates(); }

        ::urpdf::AppSettings::Instance().RecordUpdateCheck();
        if (!IsLoaded()) { co_return; }
        if (m_packaged ? m_updates.Size() != 0 : !m_tag.empty()) { ShowAvailable(); }
        else { Show(Status::Current, L"You\u2019re up to date", LastChecked(), L"Check for updates"); }
    }

    IAsyncAction UpdatesSettingsPage::Install()
    {
        Show(Status::Busy, L"Updating urPDF\u2026", L"Microsoft Store is installing the update.", L"Updating\u2026");
        auto result = co_await m_store.RequestDownloadAndInstallStorePackageUpdatesAsync(m_updates);
        if (!IsLoaded()) { co_return; }
        switch (result.OverallState())
        {
        case StorePackageUpdateState::Completed:
            Show(Status::Current, L"Update complete", L"Restart urPDF to use the new version.", L"Check for updates");
            break;
        case StorePackageUpdateState::Canceled:
            Show(Status::Available, L"Update canceled", L"An update is still available.", L"Update", Action::Install);
            break;
        default: co_await OpenStore(); break;
        }
    }

    fire_and_forget UpdatesSettingsPage::Action_Click(IInspectable const&, RoutedEventArgs const&)
    {
        auto lifetime = get_strong();
        auto action = m_action;
        ActionButton().IsEnabled(false);
        try
        {
            switch (action)
            {
            case Action::Check: co_await Check(); break;
            case Action::Install: co_await Install(); break;
            case Action::OpenStore: co_await OpenStore(); break;
            case Action::Download:
                if (!co_await Windows::System::Launcher::LaunchUriAsync(::urpdf::ReleaseUri(m_tag)))
                {
                    throw hresult_error(E_FAIL);
                }
                if (IsLoaded()) { ShowAvailable(); }
                break;
            }
            co_return;
        }
        catch (...)
        {
            if (!IsLoaded()) { co_return; }
            if (!m_packaged)
            {
                if (action == Action::Download)
                {
                    Show(Status::Warning, L"Couldn't open the release page", L"Please try again.",
                         L"Try again", Action::Download);
                }
                else
                {
                    Show(Status::Warning, L"Couldn\u2019t check for updates", to_hresult() == E_ACCESSDENIED
                        ? L"GitHub declined the request. Try again later."
                        : L"Check your internet connection and try again.", L"Try again");
                }
                co_return;
            }
        }
        try { co_await OpenStore(); }
        catch (...) { if (IsLoaded()) { ActionButton().IsEnabled(true); } }
    }
}
