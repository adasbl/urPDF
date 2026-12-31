#pragma once

// Project
#include "Settings/AppSettings.h"
#include "Settings/WindowPlacement.h"

// Standard C++
#include <functional>
#include <memory>
#include <optional>
#include <vector>

// Windows SDK / WinRT
#include <windows.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Animation.h>

namespace winrt::urPDF::implementation
{
    class WindowFullscreenController final
    {
    public:
        struct Host
        {
            winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher{ nullptr };
            winrt::Microsoft::UI::Windowing::AppWindow appWindow{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::RowDefinition titleBarRow{ nullptr };
            winrt::Microsoft::UI::Xaml::FrameworkElement appTitleBar{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::TabView mainTabView{ nullptr };
            winrt::Microsoft::UI::Xaml::FrameworkElement newTabSplitButton{ nullptr };
            winrt::Microsoft::UI::Xaml::FrameworkElement appMenuButton{ nullptr };
            winrt::Microsoft::UI::Xaml::UIElement mainToolbar{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Border mainContentBorder{ nullptr };
            winrt::Microsoft::UI::Xaml::FrameworkElement mainWindowUI{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Button fullscreenExitButton{ nullptr };
            winrt::Microsoft::UI::Xaml::FrameworkElement fullscreenExitHintBanner{ nullptr };
            winrt::Microsoft::UI::Xaml::FrameworkElement documentViewHost{ nullptr };
            winrt::Microsoft::UI::Xaml::FrameworkElement searchBar{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Control pdfScrollViewer{ nullptr };
            winrt::Microsoft::UI::Xaml::UIElement settingsOverlay{ nullptr };
            winrt::Microsoft::UI::Xaml::UIElement printOverlay{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Frame rootFrame{ nullptr };
            std::function<HWND()> getWindowHandle;
            std::function<bool()> extendsContentIntoTitleBar;
            std::function<void(winrt::Microsoft::UI::Xaml::UIElement const&)> setTitleBar;
            std::function<void()> activateWindow;
            std::function<bool()> isClosed;
            std::function<bool()> hasActiveDocument;
            std::function<void(bool)> setSidebarFullscreen;
            std::function<bool()> isTabDragging;
            std::function<bool()> isPageTextDragging;
            std::function<void()> beginCompleteDeferredPresentation;
            std::function<void(winrt::Microsoft::UI::WindowId)> onMoveSizeEntered;
            std::function<void(winrt::Microsoft::UI::WindowId)> onMoveSizeExited;
            std::function<void(winrt::Microsoft::UI::WindowId)> onRequestCloseEmptyWindow;
        };

        explicit WindowFullscreenController(Host host);
        ~WindowFullscreenController();

        WindowFullscreenController(WindowFullscreenController const&) = delete;
        WindowFullscreenController& operator=(WindowFullscreenController const&) = delete;

        void Initialize(bool deferPresentation);
        void AttachMoveSizeObserver();
        void Shutdown() noexcept;

        // Window state
        void RestoreWindowState();
        void TrackWindowState();
        void StopTrackingWindowState() noexcept;
        void CaptureWindowState();
        void SaveWindowState();

        // Fullscreen
        bool IsAppWindowFullscreen();
        bool IsFullscreen();
        bool CanEnterFullscreen();
        void EnterFullscreen();
        void ExitFullscreen();
        void ToggleFullscreen();
        void HandleToggleFullscreenAccelerator(
            winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void HandleFullscreenExitButtonPointerEntered();
        void HandleFullscreenExitButtonPointerExited();
        void ScheduleFullscreenExitButtonHide();

        // Title bar passthrough
        void UpdateTitleBarPassthroughRegions();

        // Deferred presentation (DWM cloak) & window activation
        bool IsPresentationPending() const noexcept { return m_presentationPending; }
        void SetSourceWindowToClose(winrt::Microsoft::UI::WindowId windowId);
        void PrepareForDeferredPresentation();
        void ShowPreparedWindow();
        void FinishDeferredPresentation();
        void CloseTransferredSourceWindow();
        void BringToFront();

    private:
        bool IsClosed() const;
        HWND GetWindowHandle() const;
        void SetDwmTransitionsDisabled(bool disabled) noexcept;
        void SuppressDwmTransitionsForFullscreenTransition();
        void HandleAppWindowPresenterChanged();
        void ApplyFullscreenChrome(bool fullscreen);
        void ShowFullscreenExitButton();
        void HideFullscreenExitButton();
        void ShowFullscreenExitHintBanner();
        void HideFullscreenExitHintBanner(bool immediate);
        void StartFullscreenExitHintFade(
            double fromOpacity,
            double toOpacity,
            winrt::Windows::Foundation::TimeSpan duration,
            winrt::Microsoft::UI::Xaml::Media::Animation::EasingMode easingMode,
            std::uint64_t generation,
            bool isFadeOut);
        void StopFullscreenExitHintAnimation() noexcept;
        void UpdateFullscreenExitHintLayout();
        void HandleDocumentViewPointerMoved(winrt::Windows::Foundation::Point position);

        Host m_host;
        std::shared_ptr<bool> m_alive{ std::make_shared<bool>(true) };

        urpdf::WindowState m_windowState;
        urpdf::FullscreenWindowTracker m_fullscreenTracker;
        urpdf::FullscreenExitHintState m_fullscreenExitHintState;
        std::optional<WINDOWPLACEMENT> m_preFullscreenPlacement;
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer m_fullscreenExitHideTimer{ nullptr };
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer m_fullscreenExitHintTimer{ nullptr };
        winrt::Microsoft::UI::Xaml::Media::Animation::Storyboard m_fullscreenExitHintStoryboard{ nullptr };
        winrt::event_token m_fullscreenExitHintStoryboardCompletedToken{};
        winrt::Microsoft::UI::Xaml::Input::PointerEventHandler m_documentViewPointerMovedHandler{ nullptr };
        winrt::event_token m_documentViewPointerExitedToken{};
        winrt::event_token m_documentViewSizeChangedToken{};
        winrt::event_token m_fullscreenExitHintBannerSizeChangedToken{};
        winrt::event_token m_searchBarSizeChangedToken{};
        winrt::event_token m_fullscreenExitButtonLostFocusToken{};
        winrt::event_token m_appTitleBarLayoutUpdatedToken{};
        winrt::Microsoft::UI::Xaml::Media::CompositionTarget::Rendered_revoker m_fullscreenTransitionRenderedRevoker;
        bool m_dwmTransitionsDisabled{ false };
        bool m_isPointerOverFullscreenExitButton{ false };

        winrt::Microsoft::UI::Windowing::AppWindow m_observedAppWindow{ nullptr };
        winrt::event_token m_windowChangedToken{};
        winrt::event_token m_windowClosingToken{};

        bool m_presentationPending{ false };
        winrt::Microsoft::UI::Xaml::Media::CompositionTarget::Rendered_revoker m_firstFrameRenderedRevoker;
        std::optional<winrt::Microsoft::UI::WindowId> m_sourceWindowToClose;

        winrt::Microsoft::UI::Input::InputNonClientPointerSource m_moveSizeInput{ nullptr };
        winrt::event_token m_enteredMoveSizeToken{};
        winrt::event_token m_exitedMoveSizeToken{};
        std::optional<std::vector<winrt::Windows::Graphics::RectInt32>> m_passthroughRects;
    };
}
