#pragma once

#include <winrt/Windows.Foundation.h>

namespace urpdf
{
    // Empty on success when there is no newer version. Failures propagate to the caller.
    winrt::Windows::Foundation::IAsyncOperation<winrt::hstring> CheckGitHubUpdates();
    winrt::hstring ReleaseTitle(winrt::hstring const& tag);
    winrt::Windows::Foundation::Uri ReleaseUri(winrt::hstring const& tag);
}
