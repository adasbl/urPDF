#include "pch.h"

// Corresponding
#include "SettingsHomePage.xaml.h"

// Generated
#if __has_include("SettingsHomePage.g.cpp")
#include "SettingsHomePage.g.cpp"
#endif

// Project
#include "SettingsCard.xaml.h"
#include "SettingsPage.xaml.h"
#include "Settings/SettingsNavigation.h"

namespace winrt::urPDF::implementation
{
    SettingsHomePage::SettingsHomePage()
    {
        InitializeComponent();
        PopulateCategories();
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
                if (auto self = weakThis.get())
                {
                    SettingsPage::NavigateToCategory(self->Frame(), category);
                }
            });

            children.Append(card);
        }
    }
}
