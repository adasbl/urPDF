#pragma once

// Generated
#include "SettingsCard.g.h"

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

namespace winrt::urPDF::implementation
{
    namespace xaml       = winrt::Microsoft::UI::Xaml;
    namespace foundation = winrt::Windows::Foundation;

    struct SettingsCard : SettingsCardT<SettingsCard>
    {
        SettingsCard();

        winrt::hstring Header() const noexcept;
        void Header(winrt::hstring const& value);

        winrt::hstring Description() const noexcept;
        void Description(winrt::hstring const& value);

        winrt::hstring IconGlyph() const noexcept;
        void IconGlyph(winrt::hstring const& value);

        bool IsClickEnabled() const noexcept;
        void IsClickEnabled(bool value);

        foundation::IInspectable ActionContent() const noexcept;
        void ActionContent(foundation::IInspectable const& value);

        winrt::event_token Click(xaml::RoutedEventHandler const& handler);
        void Click(winrt::event_token const& token) noexcept;

        void CardRootButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void SettingsCard_SizeChanged(foundation::IInspectable const& sender, xaml::SizeChangedEventArgs const& args);

    private:
        void UpdateVisualMode();
        void UpdateResponsiveLayout(double width);
        void UpdateAutomationProperties();

        winrt::hstring m_header;
        winrt::hstring m_description;
        winrt::hstring m_iconGlyph;
        bool m_isClickEnabled{ false };
        foundation::IInspectable m_actionContent{ nullptr };
        winrt::event<xaml::RoutedEventHandler> m_clickEvent;
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct SettingsCard : SettingsCardT<SettingsCard, implementation::SettingsCard>
    {
    };
}
