#include "pch.h"

// Corresponding
#include "Controllers/WindowFullscreenController.h"

// Project
#include "Controllers/UiFocusHelpers.h"

// Standard C++
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

// Windows SDK / WinRT
#include <commctrl.h>
#include <dwmapi.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dwmapi.lib")

namespace xaml        = winrt::Microsoft::UI::Xaml;
namespace animation   = winrt::Microsoft::UI::Xaml::Media::Animation;
namespace controls    = winrt::Microsoft::UI::Xaml::Controls;
namespace media       = winrt::Microsoft::UI::Xaml::Media;
namespace peers       = winrt::Microsoft::UI::Xaml::Automation::Peers;
namespace dispatching = winrt::Microsoft::UI::Dispatching;
namespace foundation  = winrt::Windows::Foundation;

namespace
{
    constexpr auto FullscreenExitHintTimeout = std::chrono::milliseconds(3000);
    constexpr auto FullscreenExitHintFadeInDuration = std::chrono::milliseconds(180);
    constexpr auto FullscreenExitHintFadeOutDuration = std::chrono::milliseconds(250);

    bool AreSystemAnimationsEnabled() noexcept
    {
        BOOL enabled = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) != FALSE)
        {
            return enabled != FALSE;
        }
        return true;
    }

    // Blocks SetPresenter's intermediate restored-size SetWindowPos when transitioning between Maximized and FullScreen.
    class ScopedSuppressWindowBoundsChange
    {
    public:
        explicit ScopedSuppressWindowBoundsChange(HWND hwnd, std::optional<RECT> allowedBounds = std::nullopt) noexcept
            : m_hwnd(hwnd),
              m_allowedBounds(allowedBounds)
        {
            if (m_hwnd && SetWindowSubclass(m_hwnd, &SubclassProc, SubclassId,
                reinterpret_cast<DWORD_PTR>(m_allowedBounds ? &*m_allowedBounds : nullptr)))
            {
                m_installed = true;
            }
        }

        ~ScopedSuppressWindowBoundsChange() noexcept
        {
            Release();
        }

        void Release() noexcept
        {
            if (m_installed)
            {
                RemoveWindowSubclass(m_hwnd, &SubclassProc, SubclassId);
                m_installed = false;
            }
        }

        ScopedSuppressWindowBoundsChange(ScopedSuppressWindowBoundsChange const&) = delete;
        ScopedSuppressWindowBoundsChange& operator=(ScopedSuppressWindowBoundsChange const&) = delete;

    private:
        static constexpr UINT_PTR SubclassId = 0x75525046;

        static LRESULT CALLBACK SubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
            UINT_PTR, DWORD_PTR refData) noexcept
        {
            if (msg == WM_WINDOWPOSCHANGING && lParam != 0)
            {
                auto* windowPos = reinterpret_cast<WINDOWPOS*>(lParam);
                const auto* allowed = reinterpret_cast<RECT const*>(refData);
                const bool matchesAllowed = allowed != nullptr
                    && ((windowPos->flags & SWP_NOMOVE) != 0
                        || (windowPos->x == allowed->left && windowPos->y == allowed->top))
                    && ((windowPos->flags & SWP_NOSIZE) != 0
                        || (windowPos->cx >= (allowed->right - allowed->left)
                            && windowPos->cy >= (allowed->bottom - allowed->top)));
                if (!matchesAllowed)
                {
                    windowPos->flags |= SWP_NOMOVE | SWP_NOSIZE;
                }
            }
            return DefSubclassProc(hwnd, msg, wParam, lParam);
        }

        HWND m_hwnd{};
        std::optional<RECT> m_allowedBounds;
        bool m_installed{ false };
    };
}

namespace winrt::urPDF::implementation
{
    WindowFullscreenController::WindowFullscreenController(Host host)
        : m_host(std::move(host))
    {
    }

    WindowFullscreenController::~WindowFullscreenController()
    {
        Shutdown();
    }

    bool WindowFullscreenController::IsClosed() const
    {
        return !m_alive || (m_host.isClosed && m_host.isClosed());
    }

    HWND WindowFullscreenController::GetWindowHandle() const
    {
        return m_host.getWindowHandle ? m_host.getWindowHandle() : nullptr;
    }

    void WindowFullscreenController::Initialize(bool deferPresentation)
    {
        std::weak_ptr<bool> weakAlive = m_alive;

        if (m_host.dispatcher)
        {
            m_fullscreenExitHideTimer = m_host.dispatcher.CreateTimer();
            m_fullscreenExitHideTimer.IsRepeating(false);
            m_fullscreenExitHideTimer.Interval(std::chrono::milliseconds(600));
            m_fullscreenExitHideTimer.Tick([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired() && !IsClosed())
                {
                    if (!m_isPointerOverFullscreenExitButton
                        && !IsFocusInsideElement(m_host.mainWindowUI.XamlRoot(), m_host.fullscreenExitButton))
                    {
                        m_host.fullscreenExitButton.Visibility(xaml::Visibility::Collapsed);
                    }
                }
            });

            m_fullscreenExitHintTimer = m_host.dispatcher.CreateTimer();
            m_fullscreenExitHintTimer.IsRepeating(false);
            m_fullscreenExitHintTimer.Interval(FullscreenExitHintTimeout);
            m_fullscreenExitHintTimer.Tick([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired() && !IsClosed())
                {
                    HideFullscreenExitHintBanner(false);
                }
            });
        }

        if (m_host.documentViewHost)
        {
            m_documentViewPointerMovedHandler = xaml::Input::PointerEventHandler(
                [this, weakAlive](auto const&, xaml::Input::PointerRoutedEventArgs const& args)
                {
                    if (!weakAlive.expired() && !IsClosed() && IsFullscreen())
                    {
                        HandleDocumentViewPointerMoved(args.GetCurrentPoint(m_host.documentViewHost).Position());
                    }
                });
            m_host.documentViewHost.AddHandler(xaml::UIElement::PointerMovedEvent(),
                winrt::box_value(m_documentViewPointerMovedHandler), true);
            m_documentViewPointerExitedToken = m_host.documentViewHost.PointerExited(
                [this, weakAlive](auto const&, auto const&)
                {
                    if (!weakAlive.expired() && !IsClosed() && IsFullscreen())
                    {
                        ScheduleFullscreenExitButtonHide();
                    }
                });
            m_documentViewSizeChangedToken = m_host.documentViewHost.SizeChanged(
                [this, weakAlive](auto const&, auto const&)
                {
                    if (!weakAlive.expired() && !IsClosed() && m_fullscreenExitHintState.IsActive())
                    {
                        UpdateFullscreenExitHintLayout();
                    }
                });
        }

        if (m_host.fullscreenExitHintBanner)
        {
            m_fullscreenExitHintBannerSizeChangedToken = m_host.fullscreenExitHintBanner.SizeChanged(
                [this, weakAlive](auto const&, auto const&)
                {
                    if (!weakAlive.expired() && !IsClosed() && m_fullscreenExitHintState.IsActive())
                    {
                        UpdateFullscreenExitHintLayout();
                    }
                });
        }

        if (m_host.searchBar)
        {
            m_searchBarSizeChangedToken = m_host.searchBar.SizeChanged(
                [this, weakAlive](auto const&, auto const&)
                {
                    if (!weakAlive.expired() && !IsClosed() && m_fullscreenExitHintState.IsActive())
                    {
                        UpdateFullscreenExitHintLayout();
                    }
                });
        }

        if (m_host.fullscreenExitButton)
        {
            m_fullscreenExitButtonLostFocusToken = m_host.fullscreenExitButton.LostFocus(
                [this, weakAlive](auto const&, auto const&)
                {
                    if (!weakAlive.expired() && !IsClosed() && IsFullscreen())
                    {
                        ScheduleFullscreenExitButtonHide();
                    }
                });
        }

        if (m_host.appTitleBar)
        {
            m_appTitleBarLayoutUpdatedToken = m_host.appTitleBar.LayoutUpdated(
                [this, weakAlive](auto const&, auto const&)
                {
                    if (!weakAlive.expired() && !IsClosed())
                    {
                        UpdateTitleBarPassthroughRegions();
                    }
                });
        }

        if (!deferPresentation)
        {
            RestoreWindowState();
        }
        TrackWindowState();
    }

    void WindowFullscreenController::AttachMoveSizeObserver()
    {
        if (m_moveSizeInput || !m_host.appWindow) { return; }

        const auto windowId = m_host.appWindow.Id();
        auto input = winrt::Microsoft::UI::Input::InputNonClientPointerSource::GetForWindowId(windowId);
        if (!input) { return; }

        m_moveSizeInput = input;
        std::weak_ptr<bool> weakAlive = m_alive;
        m_enteredMoveSizeToken = input.EnteredMoveSize(
            [this, weakAlive, windowId](auto const&, auto const&)
            {
                if (!weakAlive.expired() && m_host.onMoveSizeEntered)
                {
                    m_host.onMoveSizeEntered(windowId);
                }
            });
        m_exitedMoveSizeToken = input.ExitedMoveSize(
            [this, weakAlive, windowId](auto const&, auto const&)
            {
                if (!weakAlive.expired() && m_host.onMoveSizeExited)
                {
                    m_host.onMoveSizeExited(windowId);
                }
            });
    }

    void WindowFullscreenController::Shutdown() noexcept
    {
        m_alive.reset();
        try { StopTrackingWindowState(); } catch (...) {}
        if (m_fullscreenExitHideTimer)
        {
            try { m_fullscreenExitHideTimer.Stop(); } catch (...) {}
            m_fullscreenExitHideTimer = nullptr;
        }
        if (m_fullscreenExitHintTimer)
        {
            try { m_fullscreenExitHintTimer.Stop(); } catch (...) {}
            m_fullscreenExitHintTimer = nullptr;
        }
        StopFullscreenExitHintAnimation();
        m_fullscreenExitHintState.DismissImmediately();
        m_fullscreenTransitionRenderedRevoker.revoke();
        SetDwmTransitionsDisabled(false);
        if (m_documentViewPointerMovedHandler)
        {
            try
            {
                if (m_host.documentViewHost)
                {
                    m_host.documentViewHost.RemoveHandler(xaml::UIElement::PointerMovedEvent(),
                        winrt::box_value(m_documentViewPointerMovedHandler));
                }
            }
            catch (...) {}
            m_documentViewPointerMovedHandler = nullptr;
        }
        if (m_host.documentViewHost && m_documentViewPointerExitedToken)
        {
            try { m_host.documentViewHost.PointerExited(std::exchange(m_documentViewPointerExitedToken, {})); } catch (...) {}
        }
        if (m_host.documentViewHost && m_documentViewSizeChangedToken)
        {
            try { m_host.documentViewHost.SizeChanged(std::exchange(m_documentViewSizeChangedToken, {})); } catch (...) {}
        }
        if (m_host.fullscreenExitHintBanner && m_fullscreenExitHintBannerSizeChangedToken)
        {
            try { m_host.fullscreenExitHintBanner.SizeChanged(std::exchange(m_fullscreenExitHintBannerSizeChangedToken, {})); } catch (...) {}
        }
        if (m_host.searchBar && m_searchBarSizeChangedToken)
        {
            try { m_host.searchBar.SizeChanged(std::exchange(m_searchBarSizeChangedToken, {})); } catch (...) {}
        }
        if (m_host.fullscreenExitButton && m_fullscreenExitButtonLostFocusToken)
        {
            try { m_host.fullscreenExitButton.LostFocus(std::exchange(m_fullscreenExitButtonLostFocusToken, {})); } catch (...) {}
        }
        if (m_host.appTitleBar && m_appTitleBarLayoutUpdatedToken)
        {
            try { m_host.appTitleBar.LayoutUpdated(std::exchange(m_appTitleBarLayoutUpdatedToken, {})); } catch (...) {}
        }
        m_firstFrameRenderedRevoker.revoke();
        try { CloseTransferredSourceWindow(); } catch (...) {}
        if (m_moveSizeInput)
        {
            try
            {
                if (m_enteredMoveSizeToken.value)
                {
                    m_moveSizeInput.EnteredMoveSize(std::exchange(m_enteredMoveSizeToken, {}));
                }
                if (m_exitedMoveSizeToken.value)
                {
                    m_moveSizeInput.ExitedMoveSize(std::exchange(m_exitedMoveSizeToken, {}));
                }
            }
            catch (...) {}
            m_moveSizeInput = nullptr;
        }
    }

    void WindowFullscreenController::RestoreWindowState()
    {
        const auto settings = urpdf::AppSettings::Instance().Get();
        m_windowState = settings.windowState;

        HWND hwnd = GetWindowHandle();
        if (!hwnd) { return; }

        RECT defaultBounds{};
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        if (!GetWindowRect(hwnd, &defaultBounds)) { return; }
        HMONITOR monitor = settings.windowState.normalPosition
            ? urpdf::FindWindowMonitor(settings.windowState.normalPosition->monitorDevice) : nullptr;
        if (!monitor) { monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST); }
        if (!GetMonitorInfoW(monitor, &monitorInfo))
        {
            monitorInfo.rcWork = defaultBounds;
        }

        const auto placement = urpdf::ResolveWindowStartupPlacement(settings, defaultBounds, monitorInfo.rcWork);
        auto appWindow = m_host.appWindow;
        if (!appWindow) { return; }
        auto presenter = appWindow.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>();
        if (!presenter) { return; }
        if (presenter.State() != winrt::Microsoft::UI::Windowing::OverlappedPresenterState::Restored)
        {
            presenter.Restore(false);
        }

        const auto& bounds = placement.normalBounds;
        if (monitor != MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST))
        {
            // Complete the monitor DPI transition before requesting physical pixels.
            appWindow.Move({ static_cast<int32_t>(bounds.left), static_cast<int32_t>(bounds.top) });
        }
        appWindow.MoveAndResize({ static_cast<int32_t>(bounds.left), static_cast<int32_t>(bounds.top),
            static_cast<int32_t>(bounds.right - bounds.left), static_cast<int32_t>(bounds.bottom - bounds.top) });
        const auto size = appWindow.Size();
        m_windowState.normalSize = urpdf::WindowSize{ size.Width, size.Height };
        m_windowState.maximized = placement.maximized;
        if (placement.maximized) { presenter.Maximize(); }
    }

    void WindowFullscreenController::TrackWindowState()
    {
        StopTrackingWindowState();
        CaptureWindowState();

        m_observedAppWindow = m_host.appWindow;
        if (!m_observedAppWindow) { return; }

        std::weak_ptr<bool> weakAlive = m_alive;
        m_windowChangedToken = m_observedAppWindow.Changed(
            [this, weakAlive](auto const&, winrt::Microsoft::UI::Windowing::AppWindowChangedEventArgs const& args)
            {
                if (!weakAlive.expired() && !IsClosed())
                {
                    if (args.DidPresenterChange())
                    {
                        HandleAppWindowPresenterChanged();
                    }
                    CaptureWindowState();
                }
            });

        m_windowClosingToken = m_observedAppWindow.Closing(
            [this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired())
                {
                    CaptureWindowState();
                    SaveWindowState();
                }
            });
    }

    void WindowFullscreenController::StopTrackingWindowState() noexcept
    {
        if (m_observedAppWindow)
        {
            if (m_windowChangedToken)
            {
                m_observedAppWindow.Changed(std::exchange(m_windowChangedToken, {}));
            }
            if (m_windowClosingToken)
            {
                m_observedAppWindow.Closing(std::exchange(m_windowClosingToken, {}));
            }
            m_observedAppWindow = nullptr;
        }
    }

    void WindowFullscreenController::CaptureWindowState()
    {
        if (IsClosed() || !m_fullscreenTracker.ShouldCaptureWindowState(IsAppWindowFullscreen())) { return; }

        HWND hwnd = GetWindowHandle();
        if (!hwnd) { return; }

        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        if (GetWindowPlacement(hwnd, &placement))
        {
            urpdf::UpdateWindowStateFromPlacement(m_windowState, placement);
            MONITORINFOEXW monitor{};
            monitor.cbSize = sizeof(monitor);
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
            {
                const bool toolWindow = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0;
                urpdf::UpdateWindowPositionFromPlacement(m_windowState, placement, monitor, toolWindow);
            }
        }
    }

    void WindowFullscreenController::SaveWindowState()
    {
        auto& settings = urpdf::AppSettings::Instance();
        if (settings.Get().windowState != m_windowState)
        {
            settings.SetWindowState(m_windowState);
        }
    }

    bool WindowFullscreenController::IsAppWindowFullscreen()
    {
        if (IsClosed()) { return false; }
        auto appWindow = m_host.appWindow;
        return appWindow && appWindow.Presenter()
            && appWindow.Presenter().Kind() == winrt::Microsoft::UI::Windowing::AppWindowPresenterKind::FullScreen;
    }

    bool WindowFullscreenController::IsFullscreen()
    {
        return m_fullscreenTracker.active || IsAppWindowFullscreen();
    }

    bool WindowFullscreenController::CanEnterFullscreen()
    {
        if (IsClosed()
            || !m_host.mainWindowUI || m_host.mainWindowUI.Visibility() != xaml::Visibility::Visible
            || (m_host.printOverlay && m_host.printOverlay.Visibility() == xaml::Visibility::Visible)
            || (m_host.settingsOverlay && m_host.settingsOverlay.Visibility() == xaml::Visibility::Visible)
            || (m_host.rootFrame && m_host.rootFrame.Content() != nullptr))
        {
            return false;
        }
        return m_host.hasActiveDocument && m_host.hasActiveDocument();
    }

    void WindowFullscreenController::EnterFullscreen()
    {
        if (!CanEnterFullscreen() || IsFullscreen()) { return; }

        CaptureWindowState();
        m_preFullscreenPlacement.reset();
        HWND hwnd = GetWindowHandle();
        std::optional<RECT> monitorRect;
        if (hwnd)
        {
            WINDOWPLACEMENT placement{};
            placement.length = sizeof(placement);
            if (GetWindowPlacement(hwnd, &placement))
            {
                m_preFullscreenPlacement = placement;
            }
            MONITORINFO monitorInfo{};
            monitorInfo.cbSize = sizeof(monitorInfo);
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitorInfo))
            {
                monitorRect = monitorInfo.rcMonitor;
            }
        }

        bool wasMaximized = m_windowState.maximized;
        if (auto overlapped = m_host.appWindow.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>())
        {
            wasMaximized = overlapped.State() == winrt::Microsoft::UI::Windowing::OverlappedPresenterState::Maximized;
        }

        m_fullscreenTracker.BeginEnter(wasMaximized);
        SuppressDwmTransitionsForFullscreenTransition();
        try
        {
            std::optional<ScopedSuppressWindowBoundsChange> suppressBounds;
            if (wasMaximized && hwnd && monitorRect)
            {
                suppressBounds.emplace(hwnd, *monitorRect);
            }
            m_host.appWindow.SetPresenter(winrt::Microsoft::UI::Windowing::AppWindowPresenterKind::FullScreen);
            if (suppressBounds)
            {
                suppressBounds->Release();
            }
            if (wasMaximized && hwnd && monitorRect && IsAppWindowFullscreen())
            {
                RECT currentRect{};
                if (!GetWindowRect(hwnd, &currentRect) || EqualRect(&currentRect, &*monitorRect) == FALSE)
                {
                    SetWindowPos(hwnd, nullptr, monitorRect->left, monitorRect->top,
                        monitorRect->right - monitorRect->left, monitorRect->bottom - monitorRect->top,
                        SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
                }
            }
        }
        catch (...)
        {
            m_fullscreenTracker.CompleteEnter(IsAppWindowFullscreen());
            if (!m_fullscreenTracker.active) { m_preFullscreenPlacement.reset(); }
            ApplyFullscreenChrome(m_fullscreenTracker.active);
            return;
        }

        m_fullscreenTracker.CompleteEnter(IsAppWindowFullscreen());
        if (!m_fullscreenTracker.active) { m_preFullscreenPlacement.reset(); }
        ApplyFullscreenChrome(m_fullscreenTracker.active);
        if (m_fullscreenTracker.active
            && !IsFocusInsideElement(m_host.mainWindowUI.XamlRoot(), m_host.searchBar)
            && m_host.pdfScrollViewer)
        {
            m_host.pdfScrollViewer.Focus(xaml::FocusState::Programmatic);
        }
    }

    void WindowFullscreenController::ExitFullscreen()
    {
        if (IsClosed() || !IsFullscreen()) { return; }

        const bool restoreMaximized = m_fullscreenTracker.BeginExit();
        SuppressDwmTransitionsForFullscreenTransition();
        HWND hwnd = GetWindowHandle();

        try
        {
            if (IsAppWindowFullscreen())
            {
                std::optional<ScopedSuppressWindowBoundsChange> suppressBounds;
                if (restoreMaximized && hwnd)
                {
                    suppressBounds.emplace(hwnd);
                }
                m_host.appWindow.SetPresenter(winrt::Microsoft::UI::Windowing::AppWindowPresenterKind::Overlapped);
                if (suppressBounds)
                {
                    suppressBounds->Release();
                }
            }
            if (restoreMaximized)
            {
                if (hwnd && m_preFullscreenPlacement)
                {
                    WINDOWPLACEMENT placement = *m_preFullscreenPlacement;
                    placement.length = sizeof(placement);
                    placement.showCmd = SW_SHOWMAXIMIZED;
                    SetWindowPlacement(hwnd, &placement);
                }
                if (auto overlapped = m_host.appWindow.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>())
                {
                    if (overlapped.State() != winrt::Microsoft::UI::Windowing::OverlappedPresenterState::Maximized)
                    {
                        overlapped.Maximize();
                    }
                }
            }
        }
        catch (...)
        {
            m_fullscreenTracker.CompleteExit(IsAppWindowFullscreen());
            if (!m_fullscreenTracker.active) { m_preFullscreenPlacement.reset(); }
            ApplyFullscreenChrome(m_fullscreenTracker.active);
            return;
        }

        m_fullscreenTracker.CompleteExit(IsAppWindowFullscreen());
        if (!m_fullscreenTracker.active) { m_preFullscreenPlacement.reset(); }
        ApplyFullscreenChrome(m_fullscreenTracker.active);
        CaptureWindowState();
    }

    void WindowFullscreenController::ToggleFullscreen()
    {
        if (IsFullscreen())
        {
            ExitFullscreen();
        }
        else if (CanEnterFullscreen())
        {
            EnterFullscreen();
        }
    }

    void WindowFullscreenController::HandleToggleFullscreenAccelerator(
        xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (IsClosed()
            || (m_host.printOverlay && m_host.printOverlay.Visibility() == xaml::Visibility::Visible)
            || (m_host.settingsOverlay && m_host.settingsOverlay.Visibility() == xaml::Visibility::Visible)
            || (m_host.rootFrame && m_host.rootFrame.Content() != nullptr))
        {
            return;
        }

        if (IsFullscreen())
        {
            ExitFullscreen();
            args.Handled(true);
        }
        else if (CanEnterFullscreen())
        {
            EnterFullscreen();
            args.Handled(true);
        }
    }

    void WindowFullscreenController::HandleFullscreenExitButtonPointerEntered()
    {
        m_isPointerOverFullscreenExitButton = true;
        if (m_fullscreenExitHideTimer) { m_fullscreenExitHideTimer.Stop(); }
    }

    void WindowFullscreenController::HandleFullscreenExitButtonPointerExited()
    {
        m_isPointerOverFullscreenExitButton = false;
        if (IsFullscreen())
        {
            ScheduleFullscreenExitButtonHide();
        }
    }

    void WindowFullscreenController::SetDwmTransitionsDisabled(bool disabled) noexcept
    {
        if (m_dwmTransitionsDisabled == disabled) { return; }
        HWND hwnd = GetWindowHandle();
        if (!hwnd) { return; }
        const BOOL value = disabled ? TRUE : FALSE;
        if (SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &value, sizeof(value))))
        {
            m_dwmTransitionsDisabled = disabled;
        }
    }

    void WindowFullscreenController::SuppressDwmTransitionsForFullscreenTransition()
    {
        m_fullscreenTransitionRenderedRevoker.revoke();
        SetDwmTransitionsDisabled(true);

        std::weak_ptr<bool> weakAlive = m_alive;
        m_fullscreenTransitionRenderedRevoker = media::CompositionTarget::Rendered(winrt::auto_revoke,
            [this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired())
                {
                    m_fullscreenTransitionRenderedRevoker.revoke();
                    if (m_host.dispatcher)
                    {
                        m_host.dispatcher.TryEnqueue(dispatching::DispatcherQueuePriority::Low, [this, weakAlive]()
                        {
                            if (!weakAlive.expired() && !IsClosed())
                            {
                                SetDwmTransitionsDisabled(false);
                            }
                        });
                    }
                }
            });
    }

    void WindowFullscreenController::HandleAppWindowPresenterChanged()
    {
        if (IsClosed()) { return; }
        const bool appWindowFullscreen = IsAppWindowFullscreen();
        bool chromeChanged = false;
        const bool restoreMaximized = m_fullscreenTracker.SyncExternalPresenter(appWindowFullscreen, chromeChanged);
        if (restoreMaximized)
        {
            m_fullscreenTracker.transitioning = true;
            SuppressDwmTransitionsForFullscreenTransition();
            try
            {
                if (auto overlapped = m_host.appWindow.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>())
                {
                    if (overlapped.State() != winrt::Microsoft::UI::Windowing::OverlappedPresenterState::Maximized)
                    {
                        overlapped.Maximize();
                    }
                }
            }
            catch (...) {}
            m_fullscreenTracker.transitioning = false;
        }

        if (chromeChanged)
        {
            if (!m_fullscreenTracker.active) { m_preFullscreenPlacement.reset(); }
            ApplyFullscreenChrome(m_fullscreenTracker.active);
        }
        else if (!m_fullscreenTracker.active && !appWindowFullscreen)
        {
            UpdateTitleBarPassthroughRegions();
        }
    }

    void WindowFullscreenController::ApplyFullscreenChrome(bool fullscreen)
    {
        if (IsClosed()) { return; }

        HideFullscreenExitButton();
        if (m_host.setSidebarFullscreen) { m_host.setSidebarFullscreen(fullscreen); }
        if (fullscreen)
        {
            m_host.titleBarRow.Height(xaml::GridLength{ 0.0, xaml::GridUnitType::Pixel });
            m_host.appTitleBar.Visibility(xaml::Visibility::Collapsed);
            m_host.mainToolbar.Visibility(xaml::Visibility::Collapsed);
            m_host.mainContentBorder.CornerRadius(xaml::CornerRadius{ 0.0, 0.0, 0.0, 0.0 });
            m_host.mainContentBorder.BorderThickness(xaml::Thickness{ 0.0, 0.0, 0.0, 0.0 });
            ShowFullscreenExitHintBanner();
        }
        else
        {
            HideFullscreenExitHintBanner(true);
            m_host.titleBarRow.Height(xaml::GridLength{ 40.0, xaml::GridUnitType::Pixel });
            m_host.appTitleBar.Visibility(xaml::Visibility::Visible);
            m_host.mainToolbar.Visibility(xaml::Visibility::Visible);
            m_host.mainContentBorder.CornerRadius(xaml::CornerRadius{ 8.0, 8.0, 0.0, 0.0 });
            m_host.mainContentBorder.BorderThickness(xaml::Thickness{ 1.0, 0.0, 1.0, 0.0 });
            if (m_host.setTitleBar) { m_host.setTitleBar(m_host.appTitleBar); }
        }

        UpdateTitleBarPassthroughRegions();
        if (!fullscreen && m_host.dispatcher)
        {
            std::weak_ptr<bool> weakAlive = m_alive;
            m_host.dispatcher.TryEnqueue([this, weakAlive]()
            {
                if (!weakAlive.expired() && !IsClosed())
                {
                    UpdateTitleBarPassthroughRegions();
                }
            });
        }
    }

    void WindowFullscreenController::ShowFullscreenExitButton()
    {
        if (IsClosed() || !IsFullscreen()) { return; }
        HideFullscreenExitHintBanner(true);
        if (m_fullscreenExitHideTimer) { m_fullscreenExitHideTimer.Stop(); }
        m_host.fullscreenExitButton.Visibility(xaml::Visibility::Visible);
    }

    void WindowFullscreenController::ScheduleFullscreenExitButtonHide()
    {
        if (IsClosed() || m_isPointerOverFullscreenExitButton
            || IsFocusInsideElement(m_host.mainWindowUI.XamlRoot(), m_host.fullscreenExitButton))
        {
            return;
        }
        if (m_host.fullscreenExitButton.Visibility() != xaml::Visibility::Visible) { return; }
        if (m_fullscreenExitHideTimer && !m_fullscreenExitHideTimer.IsRunning())
        {
            m_fullscreenExitHideTimer.Start();
        }
    }

    void WindowFullscreenController::HideFullscreenExitButton()
    {
        m_isPointerOverFullscreenExitButton = false;
        if (m_fullscreenExitHideTimer) { m_fullscreenExitHideTimer.Stop(); }
        if (!IsClosed() && m_host.fullscreenExitButton)
        {
            m_host.fullscreenExitButton.Visibility(xaml::Visibility::Collapsed);
        }
    }

    void WindowFullscreenController::ShowFullscreenExitHintBanner()
    {
        if (IsClosed() || !IsFullscreen() || !m_host.fullscreenExitHintBanner) { return; }

        if (m_fullscreenExitHintTimer) { m_fullscreenExitHintTimer.Stop(); }
        StopFullscreenExitHintAnimation();

        const bool animate = AreSystemAnimationsEnabled();
        const auto generation = m_fullscreenExitHintState.BeginShow(animate);

        m_host.fullscreenExitHintBanner.Visibility(xaml::Visibility::Visible);
        UpdateFullscreenExitHintLayout();

        if (animate)
        {
            m_host.fullscreenExitHintBanner.Opacity(0.0);
            StartFullscreenExitHintFade(
                0.0,
                1.0,
                FullscreenExitHintFadeInDuration,
                animation::EasingMode::EaseOut,
                generation,
                false);
        }
        else
        {
            m_host.fullscreenExitHintBanner.Opacity(1.0);
        }

        if (m_host.dispatcher)
        {
            std::weak_ptr<bool> weakAlive = m_alive;
            m_host.dispatcher.TryEnqueue([this, weakAlive, generation]()
            {
                if (weakAlive.expired() || IsClosed()
                    || !m_fullscreenExitHintState.IsActive()
                    || m_fullscreenExitHintState.generation != generation
                    || !m_host.fullscreenExitHintBanner)
                {
                    return;
                }
                try
                {
                    if (auto peer = peers::FrameworkElementAutomationPeer::CreatePeerForElement(m_host.fullscreenExitHintBanner))
                    {
                        peer.RaiseAutomationEvent(peers::AutomationEvents::LiveRegionChanged);
                    }
                }
                catch (...) {}
            });
        }

        if (m_fullscreenExitHintTimer)
        {
            m_fullscreenExitHintTimer.Start();
        }
    }

    void WindowFullscreenController::HideFullscreenExitHintBanner(bool immediate)
    {
        if (m_fullscreenExitHintTimer) { m_fullscreenExitHintTimer.Stop(); }

        if (immediate)
        {
            StopFullscreenExitHintAnimation();
            const bool wasActive = m_fullscreenExitHintState.DismissImmediately();
            if (!IsClosed() && m_host.fullscreenExitHintBanner
                && (wasActive || m_host.fullscreenExitHintBanner.Visibility() != xaml::Visibility::Collapsed))
            {
                m_host.fullscreenExitHintBanner.Opacity(0.0);
                m_host.fullscreenExitHintBanner.Visibility(xaml::Visibility::Collapsed);
            }
            return;
        }

        if (IsClosed() || !m_host.fullscreenExitHintBanner)
        {
            StopFullscreenExitHintAnimation();
            m_fullscreenExitHintState.DismissImmediately();
            return;
        }

        const bool animate = AreSystemAnimationsEnabled();
        const auto transition = m_fullscreenExitHintState.BeginTimeoutHide(animate);
        if (!transition.changed) { return; }

        if (!transition.shouldAnimate)
        {
            StopFullscreenExitHintAnimation();
            m_host.fullscreenExitHintBanner.Opacity(0.0);
            m_host.fullscreenExitHintBanner.Visibility(xaml::Visibility::Collapsed);
            return;
        }

        const double currentOpacity = m_host.fullscreenExitHintBanner.Opacity();
        StopFullscreenExitHintAnimation();
        m_host.fullscreenExitHintBanner.Opacity(currentOpacity);
        StartFullscreenExitHintFade(
            currentOpacity,
            0.0,
            FullscreenExitHintFadeOutDuration,
            animation::EasingMode::EaseIn,
            transition.generation,
            true);
    }

    void WindowFullscreenController::StartFullscreenExitHintFade(
        double fromOpacity,
        double toOpacity,
        foundation::TimeSpan duration,
        animation::EasingMode easingMode,
        std::uint64_t generation,
        bool isFadeOut)
    {
        if (IsClosed() || !m_host.fullscreenExitHintBanner) { return; }

        StopFullscreenExitHintAnimation();

        animation::DoubleAnimation opacityAnimation;
        opacityAnimation.From(fromOpacity);
        opacityAnimation.To(toOpacity);
        opacityAnimation.Duration(xaml::DurationHelper::FromTimeSpan(duration));
        opacityAnimation.FillBehavior(animation::FillBehavior::HoldEnd);

        animation::CubicEase easing;
        easing.EasingMode(easingMode);
        opacityAnimation.EasingFunction(easing);

        animation::Storyboard storyboard;
        storyboard.Children().Append(opacityAnimation);
        animation::Storyboard::SetTarget(opacityAnimation, m_host.fullscreenExitHintBanner);
        animation::Storyboard::SetTargetProperty(opacityAnimation, L"Opacity");

        std::weak_ptr<bool> weakAlive = m_alive;
        m_fullscreenExitHintStoryboardCompletedToken = storyboard.Completed(
            [this, weakAlive, generation, isFadeOut](auto const&, auto const&)
            {
                if (weakAlive.expired() || IsClosed()) { return; }

                if (isFadeOut)
                {
                    if (!m_fullscreenExitHintState.CompleteFadeOut(generation)) { return; }
                    StopFullscreenExitHintAnimation();
                    if (m_host.fullscreenExitHintBanner)
                    {
                        m_host.fullscreenExitHintBanner.Opacity(0.0);
                        m_host.fullscreenExitHintBanner.Visibility(xaml::Visibility::Collapsed);
                    }
                }
                else
                {
                    if (!m_fullscreenExitHintState.CompleteFadeIn(generation)) { return; }
                    if (m_host.fullscreenExitHintBanner)
                    {
                        m_host.fullscreenExitHintBanner.Opacity(1.0);
                    }
                    StopFullscreenExitHintAnimation();
                }
            });

        m_fullscreenExitHintStoryboard = storyboard;
        storyboard.Begin();
    }

    void WindowFullscreenController::StopFullscreenExitHintAnimation() noexcept
    {
        auto storyboard = std::exchange(m_fullscreenExitHintStoryboard, nullptr);
        auto token = std::exchange(m_fullscreenExitHintStoryboardCompletedToken, {});
        if (storyboard)
        {
            if (token)
            {
                try { storyboard.Completed(token); } catch (...) {}
            }
            try { storyboard.Stop(); } catch (...) {}
        }
    }

    void WindowFullscreenController::UpdateFullscreenExitHintLayout()
    {
        if (IsClosed() || !m_host.fullscreenExitHintBanner || !m_host.documentViewHost) { return; }

        const double hostWidth = m_host.documentViewHost.ActualWidth();
        double bannerWidth = m_host.fullscreenExitHintBanner.ActualWidth();
        if (bannerWidth <= 0.0)
        {
            m_host.fullscreenExitHintBanner.Measure({
                std::numeric_limits<float>::infinity(),
                std::numeric_limits<float>::infinity()
            });
            bannerWidth = m_host.fullscreenExitHintBanner.DesiredSize().Width;
        }

        bool searchBarVisible = false;
        double searchBarLeft = 0.0;
        double searchBarBottom = 0.0;
        if (m_host.searchBar && m_host.searchBar.Visibility() == xaml::Visibility::Visible)
        {
            searchBarVisible = true;
            double searchBarWidth = m_host.searchBar.ActualWidth();
            double searchBarHeight = m_host.searchBar.ActualHeight();
            if (searchBarWidth <= 0.0 || searchBarHeight <= 0.0)
            {
                m_host.searchBar.Measure({
                    std::numeric_limits<float>::infinity(),
                    std::numeric_limits<float>::infinity()
                });
                const auto desired = m_host.searchBar.DesiredSize();
                if (searchBarWidth <= 0.0) { searchBarWidth = desired.Width; }
                if (searchBarHeight <= 0.0) { searchBarHeight = desired.Height; }
            }

            bool gotTransform = false;
            if (m_host.searchBar.IsLoaded() && m_host.documentViewHost.IsLoaded()
                && m_host.searchBar.ActualWidth() > 0.0 && m_host.searchBar.ActualHeight() > 0.0)
            {
                try
                {
                    const auto bounds = m_host.searchBar.TransformToVisual(m_host.documentViewHost).TransformBounds({
                        0.0f, 0.0f,
                        static_cast<float>(searchBarWidth),
                        static_cast<float>(searchBarHeight)
                    });
                    searchBarLeft = bounds.X;
                    searchBarBottom = bounds.Y + bounds.Height;
                    gotTransform = true;
                }
                catch (...) {}
            }
            if (!gotTransform && hostWidth > 0.0)
            {
                // Matches SearchBar's overlay StackPanel Margin="0,12,24,0" in MainWindow.xaml.
                constexpr double fallbackRightMargin = 24.0;
                constexpr double fallbackTopMargin = 12.0;
                searchBarLeft = hostWidth - fallbackRightMargin - searchBarWidth;
                searchBarBottom = fallbackTopMargin + searchBarHeight;
            }
        }

        const double topMargin = urpdf::ResolveFullscreenExitHintTopMargin(
            hostWidth, bannerWidth, searchBarVisible, searchBarLeft, searchBarBottom);
        auto margin = m_host.fullscreenExitHintBanner.Margin();
        if (margin.Top != topMargin)
        {
            margin.Top = topMargin;
            m_host.fullscreenExitHintBanner.Margin(margin);
        }
    }

    void WindowFullscreenController::HandleDocumentViewPointerMoved(foundation::Point position)
    {
        constexpr double topTriggerHeight = 32.0;
        constexpr double topKeepHeight = 72.0;

        if (m_host.isPageTextDragging && m_host.isPageTextDragging()) { return; }
        if (position.Y <= topTriggerHeight)
        {
            ShowFullscreenExitButton();
            return;
        }
        if (m_isPointerOverFullscreenExitButton || position.Y <= topKeepHeight)
        {
            if (m_host.fullscreenExitButton.Visibility() == xaml::Visibility::Visible && m_fullscreenExitHideTimer)
            {
                m_fullscreenExitHideTimer.Stop();
            }
            return;
        }
        ScheduleFullscreenExitButtonHide();
    }

    void WindowFullscreenController::UpdateTitleBarPassthroughRegions()
    {
        if (IsClosed() || !m_host.extendsContentIntoTitleBar || !m_host.extendsContentIntoTitleBar()) { return; }
        auto button = m_host.newTabSplitButton;
        if (!button) { return; }
        auto root = button.XamlRoot();
        if (!root) { return; }

        const bool titleBarVisible = !IsFullscreen() && m_host.appTitleBar.Visibility() == xaml::Visibility::Visible;
        if (titleBarVisible)
        {
            const double rightInset = m_host.appWindow.TitleBar().RightInset() / root.RasterizationScale();
            auto titleBarMargin = m_host.appTitleBar.Margin();
            if (titleBarMargin.Right != rightInset)
            {
                titleBarMargin.Right = rightInset;
                m_host.appTitleBar.Margin(titleBarMargin);
            }
        }

        using winrt::Windows::Graphics::RectInt32;
        std::vector<RectInt32> rects;

        if (titleBarVisible &&
            m_host.mainWindowUI.Visibility() == xaml::Visibility::Visible &&
            m_host.printOverlay.Visibility() != xaml::Visibility::Visible &&
            m_host.settingsOverlay.Visibility() != xaml::Visibility::Visible)
        {
            const double scale = root.RasterizationScale();

            auto toRect = [scale](xaml::FrameworkElement const& element) -> std::optional<RectInt32>
            {
                if (!element.IsLoaded() || element.ActualWidth() <= 0 || element.ActualHeight() <= 0) { return std::nullopt; }
                foundation::Rect bounds{};
                try
                {
                    bounds = element.TransformToVisual(nullptr).TransformBounds(
                        { 0, 0, static_cast<float>(element.ActualWidth()), static_cast<float>(element.ActualHeight()) });
                }
                catch (...)
                {
                    return std::nullopt;
                }
                RectInt32 rect{};
                rect.X = static_cast<int32_t>(std::floor(bounds.X * scale));
                rect.Y = static_cast<int32_t>(std::floor(bounds.Y * scale));
                rect.Width = static_cast<int32_t>(std::ceil((bounds.X + bounds.Width) * scale)) - rect.X;
                rect.Height = static_cast<int32_t>(std::ceil((bounds.Y + bounds.Height) * scale)) - rect.Y;
                if (rect.Width <= 0 || rect.Height <= 0) { return std::nullopt; }
                return rect;
            };

            if (auto buttonRect = toRect(button))
            {
                rects.push_back(*buttonRect);
            }
            if (m_host.appMenuButton)
            {
                if (auto menuRect = toRect(m_host.appMenuButton)) { rects.push_back(*menuRect); }
            }

            const auto tabView = m_host.mainTabView;
            const auto stripRect = toRect(tabView);
            if (m_host.isTabDragging && m_host.isTabDragging() && stripRect)
            {
                rects.push_back(*stripRect);
            }
            for (auto const& item : tabView.TabItems())
            {
                auto tab = item.try_as<controls::TabViewItem>();
                if (!tab) { continue; }
                auto tabRect = toRect(tab);
                if (!tabRect) { continue; }

                if (stripRect)
                {
                    const int32_t left = (std::max)(tabRect->X, stripRect->X);
                    const int32_t right = (std::min)(tabRect->X + tabRect->Width, stripRect->X + stripRect->Width);
                    if (right <= left) { continue; }
                    tabRect->X = left;
                    tabRect->Width = right - left;
                }
                rects.push_back(*tabRect);
            }
        }

        auto sameRects = [](std::vector<RectInt32> const& a, std::vector<RectInt32> const& b)
        {
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
                [](RectInt32 const& l, RectInt32 const& r)
                {
                    return l.X == r.X && l.Y == r.Y && l.Width == r.Width && l.Height == r.Height;
                });
        };
        if (m_passthroughRects && sameRects(*m_passthroughRects, rects)) { return; }

        const auto input = winrt::Microsoft::UI::Input::InputNonClientPointerSource::GetForWindowId(m_host.appWindow.Id());
        if (!input) { return; }
        const auto region = winrt::Microsoft::UI::Input::NonClientRegionKind::Passthrough;
        if (!rects.empty())
        {
            input.SetRegionRects(region, rects);
        }
        else
        {
            input.ClearRegionRects(region);
        }
        m_passthroughRects = std::move(rects);
    }

    void WindowFullscreenController::SetSourceWindowToClose(winrt::Microsoft::UI::WindowId windowId)
    {
        m_sourceWindowToClose = windowId;
    }

    void WindowFullscreenController::PrepareForDeferredPresentation()
    {
        HWND hwnd = GetWindowHandle();
        if (!hwnd) { throw winrt::hresult_no_interface(); }
        const BOOL cloak = TRUE;
        winrt::check_hresult(DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak)));
        m_presentationPending = true;
    }

    void WindowFullscreenController::ShowPreparedWindow()
    {
        if (IsClosed()) { return; }
        if (!m_presentationPending) { BringToFront(); return; }

        // A cloaked window is still composed by DWM. Wait for its initialized
        // XAML tree to render before making the native window visible to users.
        std::weak_ptr<bool> weakAlive = m_alive;
        m_firstFrameRenderedRevoker = media::CompositionTarget::Rendered(winrt::auto_revoke,
            [this, weakAlive](auto const&, auto const&)
            {
                if (weakAlive.expired() || IsClosed() || !m_host.mainWindowUI.IsLoaded()
                    || m_host.mainWindowUI.ActualWidth() <= 0)
                {
                    return;
                }
                m_firstFrameRenderedRevoker.revoke();
                if (m_host.dispatcher)
                {
                    m_host.dispatcher.TryEnqueue([this, weakAlive]
                    {
                        if (!weakAlive.expired() && m_host.beginCompleteDeferredPresentation)
                        {
                            m_host.beginCompleteDeferredPresentation();
                        }
                    });
                }
            });
        if (m_host.activateWindow) { m_host.activateWindow(); }
    }

    void WindowFullscreenController::FinishDeferredPresentation()
    {
        if (IsClosed() || !m_presentationPending) { return; }

        // Submit the rendered surface before removing the compositor's cloak.
        DwmFlush();
        HWND hwnd = GetWindowHandle();
        if (!hwnd) { throw winrt::hresult_no_interface(); }
        const BOOL cloak = FALSE;
        winrt::check_hresult(DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak)));
        m_presentationPending = false;
        BringToFront();
        DwmFlush();
        CloseTransferredSourceWindow();
    }

    void WindowFullscreenController::CloseTransferredSourceWindow()
    {
        if (auto source = std::exchange(m_sourceWindowToClose, std::nullopt))
        {
            if (m_host.onRequestCloseEmptyWindow)
            {
                m_host.onRequestCloseEmptyWindow(*source);
            }
        }
    }

    void WindowFullscreenController::BringToFront()
    {
        if (IsClosed() || m_presentationPending) { return; }
        if (auto presenter = m_host.appWindow.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>())
        {
            if (presenter.State() == winrt::Microsoft::UI::Windowing::OverlappedPresenterState::Minimized)
            {
                presenter.Restore();
            }
        }
        if (m_host.activateWindow) { m_host.activateWindow(); }

        if (HWND hwnd = GetWindowHandle())
        {
            m_host.appWindow.MoveInZOrderAtTop();
            ::SetForegroundWindow(hwnd);
        }
    }
}
