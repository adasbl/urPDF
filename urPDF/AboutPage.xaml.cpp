#include "pch.h"

// Corresponding
#include "AboutPage.xaml.h"

// Generated
#if __has_include("AboutPage.g.cpp")
#include "AboutPage.g.cpp"
#endif

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Xaml.h>

namespace xaml       = winrt::Microsoft::UI::Xaml;
namespace foundation = winrt::Windows::Foundation;

namespace winrt::urPDF::implementation
{
    void AboutPage::BackButton_Click(foundation::IInspectable const& /* sender */, xaml::RoutedEventArgs const& /* e */)
    {
        m_backRequestedEvent(*this, nullptr);
    }

    winrt::event_token AboutPage::BackRequested(foundation::EventHandler<foundation::IInspectable> const& handler)
    {
        return m_backRequestedEvent.add(handler);
    }

    void AboutPage::BackRequested(winrt::event_token const& token) noexcept
    {
        m_backRequestedEvent.remove(token);
    }
}
