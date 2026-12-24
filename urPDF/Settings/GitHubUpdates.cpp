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

    Uri ReleaseUri(hstring const& tag)
    {
        return Uri(L"https://github.com/adasbl/urPDF/releases/tag/" + tag);
    }

    IAsyncOperation<hstring> CheckGitHubUpdates()
    {
        if (HasPackageIdentity()) { throw hresult_illegal_method_call(); }
        co_await resume_background();
        ReleaseSelection releases{ ParseVersion(URPDF_APP_VERSION).value(), {} };
        Filters::HttpBaseProtocolFilter filter;
        filter.AllowUI(false);
        filter.CacheControl().ReadBehavior(Filters::HttpCacheReadBehavior::MostRecent);
        HttpClient client(filter);
        client.DefaultRequestHeaders().UserAgent().ParseAdd(L"urPDF/" URPDF_APP_VERSION);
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
        auto consider = [&](JsonObject const& release)
        {
            auto tag = release.GetNamedString(L"tag_name");
            if (releases.Consider(tag, release.GetNamedBoolean(L"draft"), release.GetNamedBoolean(L"prerelease")))
            {
                best = tag;
            }
        };
        if (releases.IncludeBeta())
        {
            for (auto const& item : JsonArray::Parse(body)) { consider(item.GetObject()); }
        }
        else { consider(JsonObject::Parse(body)); }

        if (!releases.latest) { throw hresult_error(E_FAIL); }
        co_return *releases.latest > releases.installed ? best : hstring{};
    }
}
