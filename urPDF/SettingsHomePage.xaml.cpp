#include "pch.h"

// Corresponding
#include "SettingsHomePage.xaml.h"

// Generated
#if __has_include("SettingsHomePage.g.cpp")
#include "SettingsHomePage.g.cpp"
#endif

// Project
#include "SettingsCard.xaml.h"
#include "Settings/SettingsNavigation.h"

namespace xaml = winrt::Microsoft::UI::Xaml;

namespace winrt::urPDF::implementation
{
    SettingsHomePage::SettingsHomePage()
    {
        InitializeComponent();
        PopulateCategories();
    }

    void SettingsHomePage::OnNavigatedTo(xaml::Navigation::NavigationEventArgs const& args)
    {
        if (auto host = args.Parameter().try_as<urpdf::ISettingsHostContext>())
        {
            m_host = host;
        }
    }

    void SettingsHomePage::PopulateCategories()
    {
        auto children = CategoryListPanel().Children();
        children.Clear();

        for (auto const& info : urpdf::AllSettingsCategories())
        {
            winrt::urPDF::SettingsCard card;
            card.Header(winrt::hstring{ info.title });
            card.Description(winrt::hstring{ info.description });
            card.IconGlyph(winrt::hstring{ info.iconGlyph });
            card.IsClickEnabled(true);

            const auto category = info.category;
            card.Click([weakThis = get_weak(), category](auto const&, auto const&)
            {
                if (auto self = weakThis.get(); self && self->m_host)
                {
                    self->m_host->NavigateToCategory(category);
                }
            });

            children.Append(card);
        }
    }
}
