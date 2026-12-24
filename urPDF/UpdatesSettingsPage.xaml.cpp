#include "pch.h"
#include "UpdatesSettingsPage.xaml.h"
#include "Settings/AppSettings.h"
#include "Settings/GitHubUpdates.h"
#include <shobjidl_core.h>
#include <winrt/Windows.System.h>

#if __has_include("UpdatesSettingsPage.g.cpp")
#include "UpdatesSettingsPage.g.cpp"
#endif

namespace winrt::urPDF::implementation
{
    using namespace Windows::Services::Store;
    using namespace Windows::Foundation;
    using namespace Microsoft::UI::Xaml;

    UpdatesSettingsPage::UpdatesSettingsPage() : m_packaged(::urpdf::HasPackageIdentity())
    {
        InitializeComponent();
        UpdateCard().Header(L"urPDF - Version " URPDF_APP_VERSION);
        if (m_packaged)
        {
            UpdateCard().Description(L"Updates are managed automatically by Microsoft Store.");
        }
        else
        {
            UpdateCard().Description(std::wstring_view(URPDF_APP_VERSION).starts_with(L"0.")
                ? L"Check GitHub Releases for beta and stable versions."
                : L"Check GitHub Releases for stable versions.");
            StartupToggle().IsOn(::urpdf::AppSettings::Instance().Get().checkUpdatesAtStartup);
            StartupCard().Visibility(Visibility::Visible);
        }
    }

    void UpdatesSettingsPage::Startup_Toggled(IInspectable const&, RoutedEventArgs const&)
    {
        if (!m_packaged && IsLoaded())
        {
            ::urpdf::AppSettings::Instance().SetCheckUpdatesAtStartup(StartupToggle().IsOn());
        }
    }

    void UpdatesSettingsPage::Busy(bool busy)
    {
        CheckButton().IsEnabled(!busy);
        ActionButton().IsEnabled(!busy);
    }

    IAsyncAction UpdatesSettingsPage::OpenStore()
    {
        if (!IsLoaded()) { co_return; }
        bool opened = false;
        try
        {
            opened = co_await Windows::System::Launcher::LaunchUriAsync(Uri(L"ms-windows-store://downloadsandupdates"));
        }
        catch (...) {}
        if (IsLoaded())
        {
            StatusText().Text(opened ? L"Check for updates in Microsoft Store."
                                     : L"Couldn't open Microsoft Store. Please try again later.");
        }
    }

    fire_and_forget UpdatesSettingsPage::Check_Click(IInspectable const&, RoutedEventArgs const&)
    {
        auto lifetime = get_strong();
        Busy(true);
        ActionButton().Visibility(Visibility::Collapsed);
        StatusText().Text(L"Checking for updates...");
        bool fallback = false;
        try
        {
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
            else
            {
                m_tag = co_await ::urpdf::CheckGitHubUpdates();
            }
            if (!IsLoaded()) { co_return; }
            if (m_packaged ? m_updates.Size() != 0 : !m_tag.empty())
            {
                StatusText().Text(m_packaged ? hstring(L"An update is available in Microsoft Store.")
                                            : L"Version " + m_tag + L" is available.");
                ActionButton().Content(box_value(m_packaged ? L"Update" : L"Download"));
                ActionButton().Visibility(Visibility::Visible);
            }
            else { StatusText().Text(L"You're up to date."); }
        }
        catch (...)
        {
            if (!IsLoaded()) { co_return; }
            fallback = m_packaged;
            if (!m_packaged)
            {
                StatusText().Text(to_hresult() == E_ACCESSDENIED
                    ? L"GitHub declined the request. The rate limit may have been reached. Try again later."
                    : L"Couldn't check for updates. Check your connection and try again.");
            }
        }
        if (fallback) { co_await OpenStore(); }
        if (IsLoaded()) { Busy(false); }
    }

    fire_and_forget UpdatesSettingsPage::Action_Click(IInspectable const&, RoutedEventArgs const&)
    {
        auto lifetime = get_strong();
        Busy(true);
        bool fallback = false;
        try
        {
            if (m_packaged)
            {
                StatusText().Text(L"Updating via Microsoft Store...");
                auto result = co_await m_store.RequestDownloadAndInstallStorePackageUpdatesAsync(m_updates);
                if (!IsLoaded()) { co_return; }
                if (result.OverallState() == StorePackageUpdateState::Completed)
                {
                    StatusText().Text(L"Update complete. Restart urPDF to use the new version.");
                    ActionButton().Visibility(Visibility::Collapsed);
                }
                else if (result.OverallState() == StorePackageUpdateState::Canceled)
                {
                    StatusText().Text(L"Update canceled.");
                }
                else { fallback = true; }
            }
            else if (!co_await Windows::System::Launcher::LaunchUriAsync(::urpdf::ReleaseUri(m_tag)))
            {
                throw hresult_error(E_FAIL);
            }
        }
        catch (...)
        {
            fallback = m_packaged;
            if (!m_packaged && IsLoaded()) { StatusText().Text(L"Couldn't open the release page. Please try again."); }
        }
        if (fallback) { co_await OpenStore(); }
        if (IsLoaded()) { Busy(false); }
    }
}
