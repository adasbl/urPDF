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
#include <winrt/Microsoft.UI.Xaml.Navigation.h>

namespace xaml       = winrt::Microsoft::UI::Xaml;
namespace foundation = winrt::Windows::Foundation;

namespace winrt::urPDF::implementation
{
    void AboutPage::UseSettingsLayout()
    {
        // Settings provides its own padding, breadcrumb and back button.
        AboutContent().Margin(xaml::Thickness{});
        AboutHeader().Visibility(xaml::Visibility::Collapsed);
        AboutCards().ClearValue(xaml::FrameworkElement::MaxWidthProperty());
    }

    void AboutPage::OnNavigatedTo(xaml::Navigation::NavigationEventArgs const&)
    {
        if (auto scrollViewer = AboutScrollViewer())
        {
            scrollViewer.ChangeView(nullptr, 0.0, nullptr, true);
        }
    }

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
