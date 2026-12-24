#include "pch.h"
#include "GitHubUpdates.h"
#include "ReleaseVersion.h"
#include "SettingsStore.h"

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Web.Http.h>
#include <winrt/Windows.Web.Http.Headers.h>
#include <winrt/Windows.Web.Http.Filters.h>
#include <winrt/Windows.System.Threading.h>
#include <wil/resource.h>

namespace urpdf
{
    using namespace winrt;
    using namespace Windows::Foundation;
    using namespace Windows::Web::Http;
    using namespace Windows::Data::Json;

    hstring ReleaseTitle(hstring const& tag)
    {
        std::wstring_view version{ tag };
        if (version.starts_with(L'v')) { version.remove_prefix(1); }
        return L"urPDF " + hstring(version) + L" is available";
    }

    Uri ReleaseUri(hstring const& tag)
    {
        return Uri(L"https://github.com/adasbl/urPDF/releases/tag/" + tag);
    }

    IAsyncOperation<hstring> CheckGitHubUpdates()
    {
        if (HasPackageIdentity()) { throw hresult_illegal_method_call(); }
        co_await resume_background();
        constexpr auto installed = ParseVersion(URPDF_APP_VERSION);
        static_assert(installed.has_value(), "Expected an X.Y.Z application version");
        ReleaseSelection releases{ *installed, {} };
        Filters::HttpBaseProtocolFilter filter;
        filter.AllowUI(false);
        filter.CacheControl().ReadBehavior(Filters::HttpCacheReadBehavior::MostRecent);
        HttpClient client(filter);
        client.DefaultRequestHeaders().UserAgent().ParseAdd(L"urPDF/" URPDF_APP_VERSION);
        client.DefaultRequestHeaders().Accept().ParseAdd(L"application/vnd.github+json");
        Uri endpoint(releases.IncludeBeta()
            ? L"https://api.github.com/repos/adasbl/urPDF/releases?per_page=100"
            : L"https://api.github.com/repos/adasbl/urPDF/releases/latest");
        auto request = client.GetAsync(endpoint, HttpCompletionOption::ResponseContentRead);
        auto timer = Windows::System::Threading::ThreadPoolTimer::CreateTimer(
            [request](auto const&) noexcept { try { request.Cancel(); } catch (...) {} },
            std::chrono::seconds(20));
        auto cancelTimer = wil::scope_exit([&] { timer.Cancel(); });
        auto response = co_await request;
        if (response.StatusCode() == HttpStatusCode::Forbidden || static_cast<int>(response.StatusCode()) == 429)
        {
            throw hresult_access_denied();
        }
        response.EnsureSuccessStatusCode();
        auto body = co_await response.Content().ReadAsStringAsync();
        hstring best;
        auto consider = [&](IJsonValue const& item)
        {
            if (item.ValueType() != JsonValueType::Object) { return; }
            auto release = item.GetObject();
            auto hasType = [&](hstring const& key, JsonValueType type)
            {
                return release.HasKey(key) && release.Lookup(key).ValueType() == type;
            };
            if (!hasType(L"tag_name", JsonValueType::String) || !hasType(L"draft", JsonValueType::Boolean)
                || !hasType(L"prerelease", JsonValueType::Boolean)) { return; }
            auto tag = release.GetNamedString(L"tag_name");
            if (releases.Consider(tag, release.GetNamedBoolean(L"draft"), release.GetNamedBoolean(L"prerelease")))
            {
                best = tag;
            }
        };
        if (releases.IncludeBeta())
        {
            for (auto const& item : JsonArray::Parse(body)) { consider(item); }
        }
        else { consider(JsonValue::Parse(body)); }

        if (!releases.latest) { throw hresult_error(E_FAIL); }
        co_return *releases.latest > releases.installed ? best : hstring{};
    }
}
