#pragma once

// Generated
#include "UpdatesSettingsPage.g.h"
#include <winrt/Windows.Services.Store.h>

namespace winrt::urPDF::implementation
{
    struct UpdatesSettingsPage : UpdatesSettingsPageT<UpdatesSettingsPage>
    {
        UpdatesSettingsPage();
        void Startup_Toggled(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        fire_and_forget Check_Click(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        fire_and_forget Action_Click(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);

    private:
        void Busy(bool busy);
        Windows::Foundation::IAsyncAction OpenStore();
        bool m_packaged{};
        hstring m_tag;
        Windows::Services::Store::StoreContext m_store{ nullptr };
        Windows::Foundation::Collections::IVectorView<Windows::Services::Store::StorePackageUpdate> m_updates{ nullptr };
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct UpdatesSettingsPage : UpdatesSettingsPageT<UpdatesSettingsPage, implementation::UpdatesSettingsPage>
    {
    };
}
