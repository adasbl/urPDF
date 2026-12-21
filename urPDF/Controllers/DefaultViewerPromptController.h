#pragma once

// Standard C++
#include <functional>
#include <memory>

// Windows SDK / WinRT
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

namespace winrt::urPDF::implementation
{
    class DefaultViewerPromptController final
    {
    public:
        struct Host
        {
            winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher{ nullptr };
            winrt::Microsoft::UI::Xaml::UIElement prompt{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::CheckBox dontAskAgainCheckBox{ nullptr };
            winrt::Microsoft::UI::Xaml::UIElement solidBackground{ nullptr };
            winrt::Microsoft::UI::Xaml::UIElement settingsOverlay{ nullptr };
            winrt::Microsoft::UI::Xaml::UIElement printOverlay{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Frame settingsFrame{ nullptr };
            std::function<bool()> isClosed;
            std::function<bool()> isPresentationPending;
            std::function<bool()> tryClaimPrompt;
            std::function<void()> applySettingsToWindows;
        };

        explicit DefaultViewerPromptController(Host host);
        ~DefaultViewerPromptController();

        DefaultViewerPromptController(DefaultViewerPromptController const&) = delete;
        DefaultViewerPromptController& operator=(DefaultViewerPromptController const&) = delete;

        void SchedulePrompt();
        void MaybeShowPrompt();
        void DismissPrompt();
        void HidePrompt();
        void RefreshUi();
        void SetUseSolidBackground(bool useSolidBackground);
        winrt::Windows::Foundation::IAsyncOperation<bool> OpenDefaultAppsSettingsAsync();
        void Shutdown() noexcept;

    private:
        bool IsClosed() const;
        bool IsPresentationPending() const;

        Host m_host;
        std::shared_ptr<bool> m_alive{ std::make_shared<bool>(true) };
    };
}
