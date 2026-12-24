#include "pch.h"

// Corresponding
#include "SettingsCard.xaml.h"

// Generated
#if __has_include("SettingsCard.g.cpp")
#include "SettingsCard.g.cpp"
#endif

// Windows SDK / WinRT
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>

namespace xaml       = winrt::Microsoft::UI::Xaml;
namespace automation = xaml::Automation;
namespace controls   = xaml::Controls;
namespace foundation = winrt::Windows::Foundation;

namespace winrt::urPDF::implementation
{
    namespace
    {
        constexpr double kCompactLayoutThreshold = 500.0;
    }

    SettingsCard::SettingsCard()
    {
        InitializeComponent();
    }

    winrt::hstring SettingsCard::Header() const noexcept
    {
        return m_header;
    }

    void SettingsCard::Header(winrt::hstring const& value)
    {
        m_header = value;
        HeaderTextBlock().Text(value);
        UpdateAutomationProperties();
    }

    winrt::hstring SettingsCard::Description() const noexcept
    {
        return m_description;
    }

    void SettingsCard::Description(winrt::hstring const& value)
    {
        m_description = value;
        DescriptionTextBlock().Text(value);
        DescriptionTextBlock().Visibility(value.empty() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
        UpdateAutomationProperties();
    }

    winrt::hstring SettingsCard::IconGlyph() const noexcept
    {
        return m_iconGlyph;
    }

    void SettingsCard::IconGlyph(winrt::hstring const& value)
    {
        m_iconGlyph = value;
        IconElement().Glyph(value);
        IconElement().Visibility(value.empty() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
    }

    bool SettingsCard::IsClickEnabled() const noexcept
    {
        return m_isClickEnabled;
    }

    void SettingsCard::IsClickEnabled(bool value)
    {
        if (m_isClickEnabled == value)
        {
            return;
        }
        m_isClickEnabled = value;
        UpdateVisualMode();
        UpdateResponsiveLayout(ActualWidth());
        UpdateAutomationProperties();
    }

    foundation::IInspectable SettingsCard::ActionContent() const noexcept
    {
        return m_actionContent;
    }

    void SettingsCard::ActionContent(foundation::IInspectable const& value)
    {
        m_actionContent = value;
        ActionContentPresenter().Content(value);
        ActionContentPresenter().Visibility(value ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        UpdateResponsiveLayout(ActualWidth());
        UpdateAutomationProperties();
    }

    winrt::event_token SettingsCard::Click(xaml::RoutedEventHandler const& handler)
    {
        return m_clickEvent.add(handler);
    }

    void SettingsCard::Click(winrt::event_token const& token) noexcept
    {
        m_clickEvent.remove(token);
    }

    void SettingsCard::CardRootButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const& args)
    {
        m_clickEvent(*this, args);
    }

    void SettingsCard::SettingsCard_SizeChanged(foundation::IInspectable const&, xaml::SizeChangedEventArgs const& args)
    {
        UpdateResponsiveLayout(args.NewSize().Width);
    }

    void SettingsCard::UpdateVisualMode()
    {
        auto layout = CardLayoutGrid();
        if (m_isClickEnabled)
        {
            CardRootBorder().Child(nullptr);
            CardRootBorder().Visibility(xaml::Visibility::Collapsed);
            CardRootButton().Content(layout);
            CardRootButton().Visibility(xaml::Visibility::Visible);
            ChevronIcon().Visibility(xaml::Visibility::Visible);
        }
        else
        {
            CardRootButton().Content(nullptr);
            CardRootButton().Visibility(xaml::Visibility::Collapsed);
            CardRootBorder().Child(layout);
            CardRootBorder().Visibility(xaml::Visibility::Visible);
            ChevronIcon().Visibility(xaml::Visibility::Collapsed);
        }
    }

    void SettingsCard::UpdateResponsiveLayout(double width)
    {
        auto presenter = ActionContentPresenter();
        const bool compact = !m_isClickEnabled && m_actionContent != nullptr && width > 0.0 && width < kCompactLayoutThreshold;
        if (compact)
        {
            controls::Grid::SetRow(presenter, 1);
            controls::Grid::SetColumn(presenter, 1);
            controls::Grid::SetColumnSpan(presenter, 3);
            presenter.HorizontalAlignment(xaml::HorizontalAlignment::Left);
            presenter.Margin(xaml::Thickness{ 0, 10, 0, 0 });
        }
        else
        {
            controls::Grid::SetRow(presenter, 0);
            controls::Grid::SetColumn(presenter, 2);
            controls::Grid::SetColumnSpan(presenter, m_isClickEnabled ? 1 : 2);
            presenter.HorizontalAlignment(xaml::HorizontalAlignment::Right);
            presenter.Margin(xaml::Thickness{ 0, 0, 0, 0 });
        }
    }

    void SettingsCard::UpdateAutomationProperties()
    {
        if (m_isClickEnabled)
        {
            automation::AutomationProperties::SetName(*this, L"");
            automation::AutomationProperties::SetName(CardRootButton(), m_header);
            automation::AutomationProperties::SetHelpText(CardRootButton(), m_description);
            return;
        }

        if (!m_header.empty())
        {
            automation::AutomationProperties::SetName(*this, m_header);
        }

        if (auto element = m_actionContent.try_as<xaml::DependencyObject>())
        {
            const bool isButton = m_actionContent.try_as<controls::Primitives::ButtonBase>() != nullptr;
            if (!isButton && !m_actionContent.try_as<controls::TextBlock>() && !m_header.empty() && automation::AutomationProperties::GetName(element).empty())
            {
                automation::AutomationProperties::SetName(element, m_header);
            }
            if (!m_description.empty() && automation::AutomationProperties::GetHelpText(element).empty())
            {
                automation::AutomationProperties::SetHelpText(element, m_description);
            }
        }
    }
}
