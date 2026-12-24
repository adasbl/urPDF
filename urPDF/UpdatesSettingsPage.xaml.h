#pragma once

// Generated
#include "UpdatesSettingsPage.g.h"
#include <winrt/Windows.Services.Store.h>

namespace winrt::urPDF::implementation
{
    struct UpdatesSettingsPage : UpdatesSettingsPageT<UpdatesSettingsPage>
    {
        UpdatesSettingsPage();
        void LoadSavedSettings();
        void Startup_Toggled(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void Header_SizeChanged(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::SizeChangedEventArgs const&);
        fire_and_forget Action_Click(Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);

    private:
        enum class Action { Check, Download, Install };
        enum class Status { Idle, Busy, Current, Available, Warning, Store };
        void Show(Status status, hstring const& title, hstring const& detail, hstring const& label, Action action = Action::Check);
        void ShowAvailable();
        Windows::Foundation::IAsyncAction RunAction();
        Windows::Foundation::IAsyncAction Check();
        Windows::Foundation::IAsyncAction Install();
        Windows::Foundation::IAsyncAction OpenStore();
        Action m_action{ Action::Check };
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
