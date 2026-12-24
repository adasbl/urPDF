#include "pch.h"

// Corresponding
#include "SettingsPage.xaml.h"

// Generated
#if __has_include("SettingsPage.g.cpp")
#include "SettingsPage.g.cpp"
#endif

// Project
#include "AboutPage.xaml.h"
#include "AppearanceSettingsPage.xaml.h"
#include "DefaultPdfViewerSettingsPage.xaml.h"
#include "GeneralSettingsPage.xaml.h"
#include "SettingsHomePage.xaml.h"
#include "UpdatesSettingsPage.xaml.h"

// Standard C++
#include <array>
#include <string_view>

// Windows SDK / WinRT
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.Animation.h>

namespace xaml       = winrt::Microsoft::UI::Xaml;
namespace controls   = xaml::Controls;
namespace foundation = winrt::Windows::Foundation;
namespace animation  = xaml::Media::Animation;
namespace interop    = winrt::Windows::UI::Xaml::Interop;

namespace winrt::urPDF::implementation
{
    namespace
    {
        struct CategoryPage
        {
            urpdf::SettingsCategory category;
            std::wstring_view pageTypeName;
        };

        constexpr auto kCategoryPages = std::to_array<CategoryPage>({
            { urpdf::SettingsCategory::Appearance, winrt::name_of<winrt::urPDF::AppearanceSettingsPage>() },
            { urpdf::SettingsCategory::General, winrt::name_of<winrt::urPDF::GeneralSettingsPage>() },
            { urpdf::SettingsCategory::DefaultPdfViewer, winrt::name_of<winrt::urPDF::DefaultPdfViewerSettingsPage>() },
            { urpdf::SettingsCategory::Updates, winrt::name_of<winrt::urPDF::UpdatesSettingsPage>() },
            { urpdf::SettingsCategory::About, winrt::name_of<winrt::urPDF::AboutPage>() }
        });

        interop::TypeName PageTypeForCategory(urpdf::SettingsCategory category)
        {
            for (auto const& entry : kCategoryPages)
            {
                if (entry.category == category)
                {
                    return { winrt::hstring{ entry.pageTypeName }, interop::TypeKind::Metadata };
                }
            }
            return winrt::xaml_typename<winrt::urPDF::SettingsHomePage>();
        }

        std::optional<urpdf::SettingsCategory> CategoryForPageType(interop::TypeName const& typeName)
        {
            for (auto const& entry : kCategoryPages)
            {
                if (entry.pageTypeName == typeName.Name)
                {
                    return entry.category;
                }
            }
            return std::nullopt;
        }
    }

    SettingsPage::SettingsPage()
    {
        InitializeComponent();

        AddHandler(
            xaml::UIElement::PointerPressedEvent(),
            winrt::box_value(xaml::Input::PointerEventHandler{ get_weak(), &SettingsPage::SettingsContent_PointerPressed }),
            true);

        InnerSettingsFrame().Navigate(
            winrt::xaml_typename<winrt::urPDF::SettingsHomePage>(),
            nullptr,
            animation::SuppressNavigationTransitionInfo{});
    }

    void SettingsPage::NavigateToCategory(controls::Frame const& frame, urpdf::SettingsCategory category)
    {
        if (!frame)
        {
            return;
        }

        const auto pageType = PageTypeForCategory(category);
        if (frame.SourcePageType().Name == pageType.Name)
        {
            return;
        }

        animation::SlideNavigationTransitionInfo transition;
        transition.Effect(animation::SlideNavigationTransitionEffect::FromRight);
        frame.Navigate(pageType, nullptr, transition);
    }

    void SettingsPage::SettingsContent_Loaded(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        BackButton().Focus(xaml::FocusState::Programmatic);
    }

    void SettingsPage::BackButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        NavigateBackOrClose();
    }

    void SettingsPage::BackAccelerator_Invoked(
        xaml::Input::KeyboardAccelerator const&,
        xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        args.Handled(true);
        NavigateBackOrClose();
    }

    void SettingsPage::SettingsContent_PointerPressed(
        foundation::IInspectable const&,
        xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (args.GetCurrentPoint(*this).Properties().IsXButton1Pressed())
        {
            args.Handled(true);
            NavigateBackOrClose();
        }
    }

    void SettingsPage::SettingsBreadcrumbBar_ItemClicked(
        controls::BreadcrumbBar const&,
        controls::BreadcrumbBarItemClickedEventArgs const& args)
    {
        if (args.Index() == 0 && m_currentCategory)
        {
            NavigateBackOrClose();
        }
    }

    void SettingsPage::InnerSettingsFrame_Navigated(
        foundation::IInspectable const&,
        xaml::Navigation::NavigationEventArgs const& args)
    {
        m_currentCategory = CategoryForPageType(args.SourcePageType());
        if (auto about = args.Content().try_as<winrt::urPDF::AboutPage>())
        {
            winrt::get_self<AboutPage>(about)->UseSettingsLayout();
        }
        UpdateBreadcrumbBar();
    }

    void SettingsPage::NavigateBackOrClose()
    {
        if (InnerSettingsFrame().CanGoBack())
        {
            InnerSettingsFrame().GoBack();
            return;
        }

        m_backRequestedEvent(*this, nullptr);
    }

    void SettingsPage::UpdateBreadcrumbBar()
    {
        auto items = winrt::single_threaded_vector<foundation::IInspectable>();
        for (auto const& title : urpdf::SettingsBreadcrumbTrailFor(m_currentCategory))
        {
            items.Append(winrt::box_value(winrt::hstring{ title }));
        }
        SettingsBreadcrumbBar().ItemsSource(items);
    }

    void SettingsPage::RefreshBackdropAvailability()
    {
        if (auto page = InnerSettingsFrame().Content().try_as<winrt::urPDF::AppearanceSettingsPage>())
        {
            winrt::get_self<AppearanceSettingsPage>(page)->RefreshBackdropAvailability();
        }
    }

    void SettingsPage::RefreshDefaultPdfViewerStatus()
    {
        if (auto page = InnerSettingsFrame().Content().try_as<winrt::urPDF::DefaultPdfViewerSettingsPage>())
        {
            winrt::get_self<DefaultPdfViewerSettingsPage>(page)->RefreshDefaultPdfViewerStatus();
        }
    }

    void SettingsPage::LoadSavedSettings()
    {
        auto content = InnerSettingsFrame().Content();
        if (auto appearancePage = content.try_as<winrt::urPDF::AppearanceSettingsPage>())
        {
            winrt::get_self<AppearanceSettingsPage>(appearancePage)->LoadSavedSettings();
        }
        else if (auto generalPage = content.try_as<winrt::urPDF::GeneralSettingsPage>())
        {
            winrt::get_self<GeneralSettingsPage>(generalPage)->LoadSavedSettings();
        }
        else if (auto defaultViewerPage = content.try_as<winrt::urPDF::DefaultPdfViewerSettingsPage>())
        {
            winrt::get_self<DefaultPdfViewerSettingsPage>(defaultViewerPage)->LoadSavedSettings();
        }
        else if (auto updates = content.try_as<winrt::urPDF::UpdatesSettingsPage>())
        {
            winrt::get_self<UpdatesSettingsPage>(updates)->LoadSavedSettings();
        }
    }

    winrt::event_token SettingsPage::BackRequested(foundation::EventHandler<foundation::IInspectable> const& handler)
    {
        return m_backRequestedEvent.add(handler);
    }

    void SettingsPage::BackRequested(winrt::event_token const& token) noexcept
    {
        m_backRequestedEvent.remove(token);
    }
}
