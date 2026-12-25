#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "Startup/ActivationArguments.h"
#include "Startup/ActivationChannel.h"
#include "Settings/AppSettings.h"
#include "Settings/GitHubUpdates.h"
#include "Startup/CommandLine.h"
#include "Pdf/MuPdfRuntime.h"

#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <deque>
#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Microsoft.Windows.AppLifecycle.h>
#include <winrt/Microsoft.UI.Composition.SystemBackdrops.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Dispatching.h>

using namespace winrt;
using namespace Microsoft::UI::Xaml;

namespace
{
    namespace lifecycle = winrt::Microsoft::Windows::AppLifecycle;
    namespace dispatching = winrt::Microsoft::UI::Dispatching;

    constexpr auto ActivationForwardTimeout = std::chrono::milliseconds{ 3000 };
    constexpr int StartupFailedExitCode = 1;
    constexpr int UnhandledErrorExitCode = 2;

    std::shared_ptr<urpdf::MuPdfRuntime> CreateMuPdfRuntime()
    {
#ifdef _DEBUG
        if (::GetEnvironmentVariableW(L"URPDF_SIMULATE_MUPDF_INIT_FAILURE", nullptr, 0) > 0)
        {
            throw std::runtime_error("Simulated MuPDF initialization failure.");
        }
#endif
        return std::make_shared<urpdf::MuPdfRuntime>();
    }

    void ReportStartupError() noexcept
    {
        std::wstring details;
        try { throw; }
        catch (std::exception const& error) { details = winrt::to_hstring(error.what()); }
        catch (...) {}

        std::wstring message = L"urPDF could not start because the PDF engine failed to initialize.";
        if (!details.empty()) { message += L"\n\n" + details; }
        OutputDebugStringW((L"urPDF: " + message + L"\n").c_str());
        ::MessageBoxW(nullptr, message.c_str(), L"urPDF", MB_OK | MB_ICONERROR);
    }
    
    class RedirectedActivations
    {
    public:
        using Handler = std::function<void(urpdf::ActivationPayload const&)>;

        // Any thread.
        void Post(urpdf::ActivationPayload payload)
        {
            dispatching::DispatcherQueue dispatcher{ nullptr };
            {
                std::scoped_lock lock{ m_mutex };
                m_pending.push_back(std::move(payload));
                dispatcher = m_dispatcher;
            }
            if (dispatcher) { dispatcher.TryEnqueue([this] { Drain(); }); }
        }

        // UI thread.
        void Attach(dispatching::DispatcherQueue const& dispatcher, Handler handler)
        {
            m_handler = std::move(handler);
            {
                std::scoped_lock lock{ m_mutex };
                m_dispatcher = dispatcher;
            }
            Drain();
        }

        // UI thread. Activations queued now or posted later stay pending until TakePending().
        void Detach() noexcept
        {
            {
                std::scoped_lock lock{ m_mutex };
                m_dispatcher = nullptr;
            }
            m_handler = nullptr;
        }

        // Any thread.
        std::deque<urpdf::ActivationPayload> TakePending()
        {
            std::scoped_lock lock{ m_mutex };
            return std::exchange(m_pending, {});
        }

    private:
        void Drain()
        {
            while (m_handler)
            {
                urpdf::ActivationPayload payload;
                {
                    std::scoped_lock lock{ m_mutex };
                    if (m_pending.empty()) { return; }
                    payload = std::move(m_pending.front());
                    m_pending.pop_front();
                }
                auto handler = m_handler;
                try { handler(payload); }
                catch (...) { OutputDebugStringW(L"urPDF: failed to handle a redirected activation.\n"); }
            }
        }

        std::mutex m_mutex;
        std::deque<urpdf::ActivationPayload> m_pending;
        dispatching::DispatcherQueue m_dispatcher{ nullptr };
        Handler m_handler;
    };

    RedirectedActivations& Activations()
    {
        static RedirectedActivations activations;
        return activations;
    }

    urpdf::ActivationServer& PrimaryActivationServer()
    {
        static urpdf::ActivationServer server;
        return server;
    }

    std::optional<std::wstring> CurrentExecutablePath()
    {
        std::wstring executable(32768, L'\0');
        const DWORD length = ::GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (length == 0 || length >= executable.size()) { return std::nullopt; }
        executable.resize(length);
        return executable;
    }

    void StartUrPdfProcess(std::wstring const& executable, std::wstring commandLine)
    {
        STARTUPINFOW startupInfo{};
        startupInfo.cb = sizeof(startupInfo);
        PROCESS_INFORMATION processInfo{};
        winrt::check_bool(::CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0,
            nullptr, nullptr, &startupInfo, &processInfo));
        ::CloseHandle(processInfo.hThread);
        ::CloseHandle(processInfo.hProcess);
    }

    urpdf::ActivationPayload CollectInitialActivationPayload(int argc, wchar_t const* const* argv)
    {
        urpdf::ActivationPayload payload;
        try
        {
            auto args = lifecycle::AppInstance::GetCurrent().GetActivatedEventArgs();
            if (args && args.Kind() == lifecycle::ExtendedActivationKind::File)
            {
                if (auto fileArgs = args.Data().try_as<winrt::Windows::ApplicationModel::Activation::IFileActivatedEventArgs>())
                {
                    for (auto const& item : fileArgs.Files())
                    {
                        if (auto file = item.try_as<winrt::Windows::Storage::StorageFile>())
                        {
                            const std::wstring path{ file.Path() };
                            if (!path.empty())
                            {
                                payload.filePaths.push_back(std::filesystem::path{ path }.lexically_normal().wstring());
                            }
                        }
                    }
                }
                if (!payload.filePaths.empty()) { return payload; }
            }
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: failed to read Windows App Lifecycle activation arguments; falling back to command line.\n");
        }

        for (auto& path : urpdf::DocumentPathArguments(argc, argv))
        {
            payload.filePaths.push_back(std::move(path));
        }
        return payload;
    }

    bool ClaimPrimaryOrForwardActivation(urpdf::ActivationPayload const& payload)
    {
        const std::wstring pipeName = urpdf::BuildActivationPipeName(urpdf::CurrentActivationScopeKey());
        const auto deadline = std::chrono::steady_clock::now() + ActivationForwardTimeout;

        while (true)
        {
            if (PrimaryActivationServer().TryStart(pipeName,
                [](urpdf::ActivationPayload incoming) { Activations().Post(std::move(incoming)); }))
            {
                return false;
            }

            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline)
            {
                OutputDebugStringW(L"urPDF: timed out forwarding activation to the primary instance; continuing standalone.\n");
                return false;
            }
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
            const auto result = urpdf::TryForwardActivation(pipeName, payload, remaining);
            if (result == urpdf::ForwardActivationResult::Forwarded)
            {
                return true;
            }
            if (result == urpdf::ForwardActivationResult::NotFound)
            {
                // The previous primary instance closed its pipe; retry claiming ownership.
                continue;
            }

            OutputDebugStringW(L"urPDF: failed to forward activation to the primary instance; continuing standalone.\n");
            return false;
        }
    }

    void StopReceivingActivations() noexcept
    {
        Activations().Detach();
        PrimaryActivationServer().Stop();
    }

    std::vector<urpdf::WindowCreationOptions> DocumentsFromPayload(urpdf::ActivationPayload const& payload)
    {
        std::vector<urpdf::WindowCreationOptions> documents;
        documents.reserve(payload.filePaths.size());
        for (auto const& path : payload.filePaths)
        {
            if (!path.empty())
            {
                documents.emplace_back().filePath = winrt::hstring{ path };
            }
        }
        return documents;
    }

    void RelaunchUnhandledActivations() noexcept
    {
        try
        {
            auto pending = Activations().TakePending();
            if (pending.empty()) { return; }

            auto executable = CurrentExecutablePath();
            if (!executable) { return; }

            std::vector<std::wstring> filePaths;
            bool hasEmptyLaunch = false;
            for (auto const& payload : pending)
            {
                if (payload.filePaths.empty())
                {
                    hasEmptyLaunch = true;
                    continue;
                }
                for (auto const& path : payload.filePaths)
                {
                    if (!path.empty() && path.find(L'\0') == std::wstring::npos)
                    {
                        filePaths.push_back(path);
                    }
                }
            }

            for (auto& commandLine : urpdf::BuildRelaunchCommandLines(*executable, filePaths, hasEmptyLaunch))
            {
                try
                {
                    StartUrPdfProcess(*executable, std::move(commandLine));
                }
                catch (...)
                {
                    OutputDebugStringW(L"urPDF: failed to relaunch a redirected activation.\n");
                }
            }
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: failed to relaunch redirected activations.\n");
        }
    }
}

namespace winrt::urPDF::implementation
{
    App::App()
        : App(std::make_shared<::urpdf::MuPdfRuntime>())
    {
    }

    App::App(std::shared_ptr<::urpdf::MuPdfRuntime> runtime, ::urpdf::ActivationPayload initialActivation)
        : m_muPdfRuntime(std::move(runtime)),
          m_initialActivation(std::move(initialActivation))
    {

#if defined _DEBUG && !defined DISABLE_XAML_GENERATED_BREAK_ON_UNHANDLED_EXCEPTION
        UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& e)
        {
            if (IsDebuggerPresent())
            {
                auto errorMessage = e.Message();
                __debugbreak();
            }
        });
#endif
    }

    std::shared_ptr<::urpdf::MuPdfRuntime> App::MuPdfRuntime() const noexcept
    {
        return m_muPdfRuntime;
    }

    std::uint64_t App::AllocateDocumentId() noexcept
    {
        return m_nextDocumentId++;
    }

    void App::OnLaunched([[maybe_unused]] LaunchActivatedEventArgs const& e)
    {
        DispatcherShutdownMode(Microsoft::UI::Xaml::DispatcherShutdownMode::OnLastWindowClose);

        auto dispatcher = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        StartObservingSystemTransparency(dispatcher);

        OpenActivationDocuments(DocumentsFromPayload(m_initialActivation));
        m_initialActivation.filePaths.clear();
        if (!::urpdf::HasPackageIdentity() && ::urpdf::AppSettings::Instance().Get().checkUpdatesAtStartup)
        {
            CheckUpdatesAtStartup();
        }

        Activations().Attach(dispatcher,
            [weakThis = get_weak()](::urpdf::ActivationPayload const& payload)
            {
                if (auto self = weakThis.get())
                {
                    self->OpenActivationDocuments(DocumentsFromPayload(payload));
                }
            });
    }

    fire_and_forget App::CheckUpdatesAtStartup()
    {
        auto weak = get_weak();
        try
        {
            auto tag = co_await ::urpdf::CheckGitHubUpdates();
            auto self = weak.get();
            if (!self) { co_return; }
            ::urpdf::AppSettings::Instance().RecordUpdateCheck();
            if (!tag.empty() && ::urpdf::AppSettings::Instance().Get().checkUpdatesAtStartup)
            {
                if (auto window = self->LastActiveWindow())
                {
                    get_self<MainWindow>(window)->ShowAvailableUpdate(tag);
                }
            }
        }
        catch (...) {} // Only manual checks surface errors.
    }

    void App::StartObservingSystemTransparency(Microsoft::UI::Dispatching::DispatcherQueue const& dispatcher)
    {
        if (m_uiSettings) { return; }

        try
        {
            m_uiSettings = winrt::Windows::UI::ViewManagement::UISettings{};
            m_advancedEffectsChangedRevoker = m_uiSettings.AdvancedEffectsEnabledChanged(
                winrt::auto_revoke,
                [weakThis = get_weak(), dispatcher](
                    winrt::Windows::UI::ViewManagement::UISettings const&,
                    winrt::Windows::Foundation::IInspectable const&)
                {
                    if (!dispatcher) { return; }
                    dispatcher.TryEnqueue([weakThis]
                    {
                        if (auto self = weakThis.get())
                        {
                            self->RefreshBackdropForWindows();
                        }
                    });
                });
        }
        catch (...)
        {
            m_advancedEffectsChangedRevoker.revoke();
            m_uiSettings = nullptr;
        }
    }

    void App::StopObservingSystemTransparency() noexcept
    {
        try
        {
            m_advancedEffectsChangedRevoker.revoke();
            m_uiSettings = nullptr;
        }
        catch (...)
        {
        }
    }

    void App::OpenActivationDocuments(std::vector<::urpdf::WindowCreationOptions> const& documents)
    {
        if (!documents.empty() && ::urpdf::AppSettings::Instance().Get().openFilesInExistingWindow)
        {
            auto next = documents.begin();
            auto window = LastActiveWindow();
            if (window)
            {
                get_self<MainWindow>(window)->BringToFront();
            }
            else if (next != documents.end())
            {
                window = CreateWindow(*next++);
            }
            if (window)
            {
                auto target = get_self<MainWindow>(window);
                for (; next != documents.end(); ++next) { target->OpenDocument(*next); }
                return;
            }
        }

        if (documents.empty())
        {
            CreateWindow();
            return;
        }
        for (auto const& document : documents) { CreateWindow(document); }
    }

    void App::WindowActivated(winrt::urPDF::MainWindow const& window)
    {
        auto entry = std::find(m_windows.begin(), m_windows.end(), window);
        if (entry != m_windows.end()) { m_lastActiveWindow = winrt::make_weak(*entry); }
    }

    winrt::urPDF::MainWindow App::LastActiveWindow() const
    {
        auto isAvailable = [this](Window const& window)
        {
            return std::find(m_windows.begin(), m_windows.end(), window) != m_windows.end()
                && std::find(m_pendingWindowCloses.begin(), m_pendingWindowCloses.end(), window.AppWindow().Id()) == m_pendingWindowCloses.end();
        };

        if (auto window = m_lastActiveWindow.get(); window && isAvailable(window))
        {
            return window.as<winrt::urPDF::MainWindow>();
        }

        for (auto window = m_windows.rbegin(); window != m_windows.rend(); ++window)
        {
            if (isAvailable(*window)) { return window->as<winrt::urPDF::MainWindow>(); }
        }
        return nullptr;
    }

    winrt::urPDF::MainWindow App::CreateWindow(::urpdf::WindowCreationOptions const& options)
    {
        if (!m_muPdfRuntime) { throw hresult_error(RO_E_CLOSED); }
        auto window = make<MainWindow>(options);
        window.Closed([weakThis = get_weak(), id = window.AppWindow().Id()](IInspectable const& sender, WindowEventArgs const&)
        {
            if (auto self = weakThis.get())
            {
                auto closedWindow = sender.as<Window>();
                std::erase(self->m_windows, closedWindow);
                if (auto lastActive = self->m_lastActiveWindow.get(); !lastActive || lastActive == closedWindow)
                {
                    self->m_lastActiveWindow = nullptr;
                }
                self->m_windowsInMoveSize.erase(id.Value);
                std::erase(self->m_pendingWindowCloses, id);
                self->SchedulePendingWindowCloses();
                if (self->m_windows.empty() && self->m_muPdfRuntime)
                {
                    self->StopObservingSystemTransparency();
                    StopReceivingActivations();
                    auto runtime = std::move(self->m_muPdfRuntime);
                    runtime->Work().Stop();
                }
            }
        });
        if (options.deferPresentation) { get_self<MainWindow>(window)->PrepareForDeferredPresentation(); }
        m_windows.push_back(window);
        if (!options.deferPresentation) { get_self<MainWindow>(window)->BringToFront(); }
        return window;
    }

    winrt::urPDF::MainWindow App::FindWindow(Microsoft::UI::WindowId const& id) const
    {
        for (auto const& window : m_windows)
        {
            if (window.AppWindow().Id() == id) { return window.as<winrt::urPDF::MainWindow>(); }
        }
        return nullptr;
    }

    winrt::urPDF::MainWindow App::FindWindowForTab(Microsoft::UI::Xaml::Controls::TabViewItem const& tab) const
    {
        if (!tab) { return nullptr; }
        for (auto const& window : m_windows)
        {
            auto mainWindow = window.as<winrt::urPDF::MainWindow>();
            uint32_t index;
            if (get_self<MainWindow>(mainWindow)->MainTabView().TabItems().IndexOf(tab, index)) { return mainWindow; }
        }
        return nullptr;
    }

    void App::RequestCloseEmptyWindow(Microsoft::UI::WindowId const& id)
    {
        if (std::find(m_pendingWindowCloses.begin(), m_pendingWindowCloses.end(), id) == m_pendingWindowCloses.end())
        {
            m_pendingWindowCloses.push_back(id);
        }
        SchedulePendingWindowCloses();
    }

    void App::RefreshTabDragRegions()
    {
        for (auto const& window : m_windows)
        {
            get_self<MainWindow>(window.as<winrt::urPDF::MainWindow>())->UpdateTitleBarPassthroughRegions();
        }
    }

    void App::WindowMoveSizeEntered(Microsoft::UI::WindowId const& id)
    {
        m_windowsInMoveSize.insert(id.Value);
    }

    void App::WindowMoveSizeExited(Microsoft::UI::WindowId const& id)
    {
        m_windowsInMoveSize.erase(id.Value);
        SchedulePendingWindowCloses();
    }

    void App::SchedulePendingWindowCloses()
    {
        if (m_windowCloseQueued || m_pendingWindowCloses.empty() || !m_windowsInMoveSize.empty()) { return; }
        auto dispatcher = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        m_windowCloseQueued = dispatcher && dispatcher.TryEnqueue(Microsoft::UI::Dispatching::DispatcherQueuePriority::Low,
            [weakThis = get_weak()]
            {
                auto self = weakThis.get();
                if (!self) { return; }
                self->m_windowCloseQueued = false;
                if (!self->m_windowsInMoveSize.empty()) { return; }
                auto pending = std::exchange(self->m_pendingWindowCloses, {});
                for (auto const& id : pending)
                {
                    if (auto window = self->FindWindow(id))
                    {
                        get_self<MainWindow>(window)->CloseIfEmpty();
                    }
                }
            });
    }

    void App::ApplySettingsToWindows()
    {
        auto windows = m_windows;
        for (auto const& window : windows)
        {
            get_self<MainWindow>(window.as<winrt::urPDF::MainWindow>())->LoadSettings();
        }
    }

    void App::RefreshBackdropForWindows()
    {
        auto windows = m_windows;
        for (auto const& window : windows)
        {
            get_self<MainWindow>(window.as<winrt::urPDF::MainWindow>())->RefreshBackdrop();
        }
    }

    ::urpdf::BackdropCapabilities App::QueryBackdropCapabilities() const noexcept
    {
        bool micaSupported = false;
        bool advancedEffectsEnabled = false;
        try
        {
            micaSupported = winrt::Microsoft::UI::Composition::SystemBackdrops::MicaController::IsSupported();
        }
        catch (...)
        {
        }
        try
        {
            auto uiSettings = m_uiSettings ? m_uiSettings : winrt::Windows::UI::ViewManagement::UISettings{};
            advancedEffectsEnabled = uiSettings.AdvancedEffectsEnabled();
        }
        catch (...)
        {
        }
        return { micaSupported, advancedEffectsEnabled };
    }

    void App::ExitApplication()
    {
        auto windows = m_windows;
        for (auto const& window : windows)
        {
            window.Close();
        }
    }

    bool App::TryClaimDefaultPdfViewerPrompt() noexcept
    {
        if (m_defaultPdfViewerPromptClaimed) { return false; }
        m_defaultPdfViewerPromptClaimed = true;
        return true;
    }
}

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    winrt::init_apartment(winrt::apartment_type::single_threaded);

    if (auto exitCode = urpdf::RunCommandLine(__argc, __wargv))
    {
        return *exitCode;
    }

    std::shared_ptr<urpdf::MuPdfRuntime> runtime;
    try
    {
        runtime = CreateMuPdfRuntime();
    }
    catch (...)
    {
        ReportStartupError();
        return StartupFailedExitCode;
    }

    auto initialPayload = CollectInitialActivationPayload(__argc, __wargv);

    bool redirected = false;
    try { redirected = ClaimPrimaryOrForwardActivation(initialPayload); }
    catch (...) { OutputDebugStringW(L"urPDF: failed to coordinate single-instance activation.\n"); }
    if (redirected) { return 0; }

    try
    {
        Application::Start(
            [&runtime, &initialPayload](auto&&)
            {
                ::winrt::make<::winrt::urPDF::implementation::App>(runtime, std::move(initialPayload));
            });
    }
    catch (...)
    {
        OutputDebugStringW(L"urPDF: the application stopped after an unhandled error.\n");
        StopReceivingActivations();
        runtime->Work().Stop();
        runtime->Work().Wait();
        return UnhandledErrorExitCode;
    }
    StopReceivingActivations();
    RelaunchUnhandledActivations();
    runtime->Work().Stop();
    runtime->Work().Wait();

    return 0;
}
