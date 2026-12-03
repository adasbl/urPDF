#include "pch.h"

// Corresponding
#include "MainWindow.xaml.h"
#include "Core/BackgroundWork.h"
#include "Pdf/MuPdfDocument.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

// Project
#include "Controllers/DefaultViewerPromptController.h"
#include "Controllers/DocumentSearchController.h"
#include "Controllers/PageImageExporter.h"
#include "Controllers/PageSelectionController.h"
#include "Controllers/WindowFullscreenController.h"
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PageOverlayController.h"
#include "Rendering/PageOverlayRenderer.h"
#include "Rendering/PdfPageRasterizer.h"
#include "Settings/AppSettings.h"
#include "App.xaml.h"
#include "Core/PdfRenderScale.h"
#include "SettingsPage.h"
#include "AboutPage.h"

// External libraries
extern "C" {
#include <mupdf/fitz.h>
}

// Standard C++
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <exception>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>

// Windows SDK / WinRT
#include <shobjidl_core.h>
#include <microsoft.ui.xaml.window.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Pickers.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.DragDrop.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.System.Threading.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Windows.UI.Xaml.Interop.h>


namespace xaml        = winrt::Microsoft::UI::Xaml;
namespace controls    = winrt::Microsoft::UI::Xaml::Controls;
namespace media       = winrt::Microsoft::UI::Xaml::Media;
namespace imaging     = winrt::Microsoft::UI::Xaml::Media::Imaging;
namespace dispatching = winrt::Microsoft::UI::Dispatching;
namespace backdrops   = winrt::Microsoft::UI::Composition::SystemBackdrops;

namespace foundation = winrt::Windows::Foundation;
namespace graphics   = winrt::Windows::Graphics::Imaging;
namespace storage    = winrt::Windows::Storage;
namespace pickers    = winrt::Windows::Storage::Pickers;

namespace
{
    constexpr int PrefetchPageCount = 2;
    constexpr int SlotRetainMarginPages = 3;
    constexpr auto ZoomRenderDebounce = std::chrono::milliseconds(200);
    constexpr auto DpiRenderDebounce = std::chrono::milliseconds(200);
    constexpr wchar_t TabDragProperty[] = L"urPDF.Tab";

    struct TabDragKeyboardState
    {
        HHOOK hook{};
        bool cancelled{};
        controls::TabViewItem tab{ nullptr };
        void Stop()
        {
            if (hook) { UnhookWindowsHookEx(std::exchange(hook, nullptr)); }
        }
        ~TabDragKeyboardState() { Stop(); }
    };
    thread_local TabDragKeyboardState TabDragKeyboard;

    LRESULT CALLBACK TrackTabDragKey(int code, WPARAM key, LPARAM state)
    {
        if (code >= 0 && key == VK_ESCAPE && !(state & 0x80000000)) { TabDragKeyboard.cancelled = true; }
        return CallNextHookEx(nullptr, code, key, state);
    }

    struct EmptyTabContent : winrt::implements<EmptyTabContent, foundation::IStringable>
    {
        winrt::hstring ToString() const { return {}; }
    };

    controls::TabViewItem CreateTabItem()
    {
        controls::TabViewItem tab;
        tab.Content(winrt::make<EmptyTabContent>());
        return tab;
    }

    controls::TabViewItem DraggedTab(xaml::DragEventArgs const& args)
    {
        auto properties = args.DataView().Properties();
        return properties.HasKey(TabDragProperty) ? TabDragKeyboard.tab : nullptr;
    }

    bool IsTabListDrag(xaml::DragEventArgs const& args)
    {
        auto element = args.OriginalSource().try_as<xaml::DependencyObject>();
        while (element)
        {
            if (element.try_as<controls::Primitives::TabViewListView>()) { return true; }
            element = media::VisualTreeHelper::GetParent(element);
        }
        return false;
    }

    std::filesystem::path ExecutableDirectory()
    {
        std::wstring path(MAX_PATH, L'\0');
        while (true)
        {
            const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
            if (length == 0) { winrt::throw_last_error(); }
            if (length < path.size())
            {
                path.resize(length);
                return std::filesystem::path{ path }.parent_path();
            }
            path.resize(path.size() * 2);
        }
    }

    bool IsPdfFile(storage::StorageFile const& file)
    {
        std::wstring fileType{ file.FileType() };
        std::transform(fileType.begin(), fileType.end(), fileType.begin(), [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
        return fileType == L".pdf";
    }

    winrt::hstring CurrentOpenErrorMessage()
    {
        try { throw; }
        catch (winrt::hresult_error const& error) { return error.message(); }
        catch (std::exception const& error) { return winrt::to_hstring(error.what()); }
        catch (...) { return L"The document could not be opened."; }
    }

    struct DocumentLayoutResult
    {
        int pagecount{ 0 };
        std::vector<fz_rect> pageBounds;
    };

    struct PageRenderResult
    {
        std::optional<winrt::urPDF::implementation::SoftwarePageBitmap> bitmap;
        winrt::urPDF::implementation::PageRenderMetrics metrics;
        bool rendered{ false };
    };

    void ZoomAroundViewportCenter(controls::ScrollViewer const& scrollViewer, float targetZoom)
    {
        const double currentZoom = scrollViewer.ZoomFactor();
        const double halfViewportWidth = scrollViewer.ViewportWidth() / 2.0;
        const double halfViewportHeight = scrollViewer.ViewportHeight() / 2.0;
        const double centerX = (scrollViewer.HorizontalOffset() + halfViewportWidth) / currentZoom;
        const double centerY = (scrollViewer.VerticalOffset() + halfViewportHeight) / currentZoom;

        scrollViewer.ChangeView( (std::max)(0.0, centerX * targetZoom - halfViewportWidth), (std::max)(0.0, centerY * targetZoom - halfViewportHeight), targetZoom);
    }
}


namespace winrt::urPDF::implementation
{
    // MAINWINDOW
    MainWindow::~MainWindow()
    {
        ShutdownMuPdfWork();
    }

    void MainWindow::ShutdownMuPdfWork() noexcept
    {
        if (m_isClosed) { return; }
        m_isClosed = true;
        if (m_pageSelectionController) { m_pageSelectionController->Shutdown(); }
        if (m_pageImageExporter) { m_pageImageExporter->Shutdown(); }
        if (m_documentSearchController) { m_documentSearchController->Shutdown(); }
        if (m_pageOverlayController) { m_pageOverlayController->Shutdown(); }
        if (m_defaultViewerPromptController) { m_defaultViewerPromptController->Shutdown(); }
        if (m_windowFullscreenController) { m_windowFullscreenController->Shutdown(); }
        m_workCancelled->store(true, std::memory_order_release);
        for (auto const& tabEntry : m_openedTabs)
        {
            tabEntry.second->CancelWork();
        }
        if (m_loadingTab)
        {
            m_loadingTab->CancelWork(false);
        }
        m_loadingTab.reset();
        m_loadingTargetTab.reset();
        m_openedTabs.clear();
        m_pendingOpens.clear();
        m_runtime.reset();
        try { if (m_openErrorDialog) { m_openErrorDialog.Hide(); } } catch (...) {}
        CancelPendingViewStateSave();
        try { DetachDpiObserver(); } catch (...) {}
        try { CancelPendingZoomRender(); } catch (...) {}
        m_printController.Shutdown();
        m_pageBitmapCache = PageBitmapCache{ 256ull * 1024ull * 1024ull };
    }

    MainWindow::MainWindow()
        : MainWindow(urpdf::WindowCreationOptions{})
    {
    }

    MainWindow::MainWindow(urpdf::WindowCreationOptions const& options)
        : m_runtime(xaml::Application::Current().as<App>()->MuPdfRuntime()),
          m_createInitialEmptyTab(options.createInitialEmptyTab)
    {
        if (options.file || !options.filePath.empty()) { m_pendingOpens.push_back({ options }); }
        InitializeComponent();

        m_windowFullscreenController = std::make_unique<WindowFullscreenController>(
            WindowFullscreenController::Host{
                .dispatcher = DispatcherQueue(),
                .appWindow = AppWindow(),
                .titleBarRow = TitleBarRow(),
                .appTitleBar = AppTitleBar(),
                .mainTabView = MainTabView(),
                .newTabSplitButton = NewTabSplitButton(),
                .mainToolbar = MainToolbar(),
                .mainContentBorder = MainContentBorder(),
                .mainWindowUI = MainWindowUI(),
                .fullscreenExitButton = FullscreenExitButton(),
                .documentViewHost = DocumentViewHost(),
                .searchBar = SearchBar(),
                .pdfScrollViewer = PdfScrollViewer(),
                .settingsOverlay = SettingsOverlay(),
                .rootFrame = RootFrame(),
                .getWindowHandle = [this]() -> HWND
                {
                    HWND hwnd{};
                    if (auto nativeWindow = try_as<::IWindowNative>(); nativeWindow && SUCCEEDED(nativeWindow->get_WindowHandle(&hwnd)))
                    {
                        return hwnd;
                    }
                    return nullptr;
                },
                .extendsContentIntoTitleBar = [this] { return ExtendsContentIntoTitleBar(); },
                .setTitleBar = [this](xaml::UIElement const& titleBar) { SetTitleBar(titleBar); },
                .activateWindow = [this] { Activate(); },
                .isClosed = [this] { return m_isClosed; },
                .hasActiveDocument = [this]
                {
                    auto session = SelectedPdfDocument();
                    return session && session->m_layoutLoaded;
                },
                .isTabDragging = [] { return TabDragKeyboard.tab != nullptr; },
                .isPageTextDragging = [this] { return m_pageSelectionController && m_pageSelectionController->IsDragging(); },
                .beginCompleteDeferredPresentation = [this] { CompleteDeferredPresentation(); },
                .onMoveSizeEntered = [](winrt::Microsoft::UI::WindowId windowId)
                {
                    xaml::Application::Current().as<App>()->WindowMoveSizeEntered(windowId);
                },
                .onMoveSizeExited = [](winrt::Microsoft::UI::WindowId windowId)
                {
                    xaml::Application::Current().as<App>()->WindowMoveSizeExited(windowId);
                },
                .onRequestCloseEmptyWindow = [](winrt::Microsoft::UI::WindowId windowId)
                {
                    xaml::Application::Current().as<App>()->RequestCloseEmptyWindow(windowId);
                }
            });

        m_defaultViewerPromptController = std::make_unique<DefaultViewerPromptController>(
            DefaultViewerPromptController::Host{
                .dispatcher = DispatcherQueue(),
                .prompt = DefaultPdfViewerPrompt(),
                .dontAskAgainCheckBox = DefaultPdfViewerDontAskAgainCheckBox(),
                .solidBackground = DefaultPdfViewerPromptSolidBackground(),
                .settingsOverlay = SettingsOverlay(),
                .settingsFrame = SettingsFrame(),
                .isClosed = [this] { return m_isClosed; },
                .isPresentationPending = [this] { return m_windowFullscreenController->IsPresentationPending(); },
                .tryClaimPrompt = [] { return xaml::Application::Current().as<App>()->TryClaimDefaultPdfViewerPrompt(); },
                .applySettingsToWindows = [] { xaml::Application::Current().as<App>()->ApplySettingsToWindows(); }
            });

        m_pageOverlayController = std::make_unique<PageOverlayController>(
            PageOverlayController::Host{
                .dispatcher = DispatcherQueue(),
                .pagesRepeater = PagesRepeater(),
                .runtime = m_runtime,
                .workCancelled = m_workCancelled,
                .isClosed = [this] { return m_isClosed; },
                .selectedSession = [this] { return SelectedPdfDocument(); },
                .ownsDocument = [this](std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId)
                {
                    return OwnsDocument(session, documentId);
                },
                .layoutRotation = [this] { return m_layoutRotation; },
                .onBeforeClearOverlays = [this](std::uint64_t documentId)
                {
                    if (m_pageSelectionController) { m_pageSelectionController->HandleOverlaysClearing(documentId); }
                },
                .onLinkActivated = [this]
                {
                    if (m_pageSelectionController) { m_pageSelectionController->ClearLastPageTextClick(); }
                },
                .scrollToPage = [this](int32_t page) { ScrollToPage(page); },
                .ensurePageText = [this](std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
                {
                    if (m_pageSelectionController) { m_pageSelectionController->EnsurePageText(session, pageIndex); }
                },
                .onPageConfigured = [this](std::shared_ptr<PdfDocumentSession> const& session)
                {
                    TryRecordFirstVisiblePage(session);
                }
            });

        m_documentSearchController = std::make_unique<DocumentSearchController>(
            DocumentSearchController::Host{
                .dispatcher = DispatcherQueue(),
                .searchBar = SearchBar(),
                .searchTextBox = SearchTextBox(),
                .searchStatusText = SearchStatusText(),
                .searchProgressRing = SearchProgressRing(),
                .searchPreviousButton = SearchPreviousButton(),
                .searchNextButton = SearchNextButton(),
                .searchButton = SearchButton(),
                .pdfScrollViewer = PdfScrollViewer(),
                .settingsOverlay = SettingsOverlay(),
                .rootFrame = RootFrame(),
                .runtime = m_runtime,
                .workCancelled = m_workCancelled,
                .overlayController = m_pageOverlayController.get(),
                .isClosed = [this] { return m_isClosed; },
                .selectedSession = [this] { return SelectedPdfDocument(); },
                .ownsDocument = [this](std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId)
                {
                    return OwnsDocument(session, documentId);
                },
                .visiblePageNumber = [this](std::shared_ptr<PdfDocumentSession> const& session)
                {
                    return VisiblePageNumber(session);
                },
                .readViewGeometry = [this](std::shared_ptr<PdfDocumentSession> const& session,
                    std::vector<urpdf::PageRect>& pages, urpdf::ViewportGeometry& viewport)
                {
                    ReadViewGeometry(session, pages, viewport);
                }
            });

        m_pageImageExporter = std::make_unique<PageImageExporter>(
            PageImageExporter::Host{
                .dispatcher = DispatcherQueue(),
                .runtime = m_runtime,
                .workCancelled = m_workCancelled,
                .isClosed = [this] { return m_isClosed; },
                .getWindowHandle = [this]() -> HWND
                {
                    HWND hwnd{};
                    if (auto nativeWindow = try_as<::IWindowNative>(); nativeWindow && SUCCEEDED(nativeWindow->get_WindowHandle(&hwnd)))
                    {
                        return hwnd;
                    }
                    return nullptr;
                }
            });

        m_pageSelectionController = std::make_unique<PageSelectionController>(
            PageSelectionController::Host{
                .dispatcher = DispatcherQueue(),
                .pdfScrollViewer = PdfScrollViewer(),
                .pagesRepeater = PagesRepeater(),
                .pagesLayout = PagesLayout(),
                .documentContextMenu = DocumentContextMenu(),
                .settingsOverlay = SettingsOverlay(),
                .rootFrame = RootFrame(),
                .runtime = m_runtime,
                .workCancelled = m_workCancelled,
                .overlayController = m_pageOverlayController.get(),
                .imageExporter = m_pageImageExporter.get(),
                .searchController = m_documentSearchController.get(),
                .fullscreenController = m_windowFullscreenController.get(),
                .isClosed = [this] { return m_isClosed; },
                .selectedSession = [this] { return SelectedPdfDocument(); },
                .presentedSession = [this] { return m_presentedTab.lock(); },
                .ownsDocument = [this](std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId)
                {
                    return OwnsDocument(session, documentId);
                },
                .isViewStatePending = [this] { return m_viewStateGuard.IsPending(); },
                .getRasterizationScale = [this] { return GetRasterizationScale(); }
            });

        m_zoomRenderTimer = DispatcherQueue().CreateTimer();
        m_zoomRenderTimer.IsRepeating(false);
        m_zoomRenderTimer.Interval(ZoomRenderDebounce);
        m_zoomRenderTimer.Tick([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                self->m_zoomDebounceElapsed = true;
                self->ApplyPendingRenderZoom();
            }
        });

        m_dpiRenderTimer = DispatcherQueue().CreateTimer();
        m_dpiRenderTimer.IsRepeating(false);
        m_dpiRenderTimer.Interval(DpiRenderDebounce);
        m_dpiRenderTimer.Tick([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                self->ApplyPendingDpiRefresh();
            }
        });

        FitPageSplitButton().Loaded([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get(); self && !self->m_isClosed)
            {
                self->SyncFitPageSplitButtonVisuals();
            }
        });
        FitPageSplitButton().IsEnabledChanged([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get(); self && !self->m_isClosed)
            {
                self->SyncFitPageSplitButtonVisuals();
                self->DispatcherQueue().TryEnqueue([weakThis]()
                {
                    if (auto delayedSelf = weakThis.get(); delayedSelf && !delayedSelf->m_isClosed)
                    {
                        delayedSelf->SyncFitPageSplitButtonVisuals();
                    }
                });
            }
        });

        PdfScrollViewer().Loaded([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                self->AttachDpiObserver();
            }
        });

        PdfScrollViewer().Unloaded([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                if (self->m_pageSelectionController) { self->m_pageSelectionController->HandleScrollViewerUnloaded(); }
                self->DetachDpiObserver();
            }
        });

        PdfScrollViewer().LayoutUpdated([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                self->QueuePendingViewStateSave();
            }
        });

        Closed([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                if (self->m_windowFullscreenController) { self->m_windowFullscreenController->SaveWindowState(); }
                self->ShutdownMuPdfWork();
            }
        });

        Activated([weakThis = get_weak()](auto const&, xaml::WindowActivatedEventArgs const& args)
        {
            auto self = weakThis.get();
            if (!self || self->m_isClosed) { return; }
            if (args.WindowActivationState() == xaml::WindowActivationState::Deactivated)
            {
                if (self->m_pageSelectionController) { self->m_pageSelectionController->HandleWindowDeactivated(); }
                if (self->m_windowFullscreenController && self->m_windowFullscreenController->IsFullscreen())
                {
                    self->m_windowFullscreenController->ScheduleFullscreenExitButtonHide();
                }
                return;
            }
            xaml::Application::Current().as<App>()->WindowActivated(*self);
            self->m_defaultViewerPromptController->RefreshUi();
        });

        AppWindow().SetIcon((ExecutableDirectory() / L"Assets" / L"logo.ico").wstring());

        ExtendsContentIntoTitleBar(true);
        SetTitleBar(AppTitleBar());

        LoadSettings();

        m_windowFullscreenController->Initialize(options.deferPresentation);
    }

    void MainWindow::ToggleFullscreen_Invoked(xaml::Input::KeyboardAccelerator const&,
        xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (m_windowFullscreenController)
        {
            m_windowFullscreenController->HandleToggleFullscreenAccelerator(args);
        }
    }

    void MainWindow::FullscreenButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_windowFullscreenController) { m_windowFullscreenController->ToggleFullscreen(); }
    }

    void MainWindow::FullscreenExitButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_windowFullscreenController) { m_windowFullscreenController->ExitFullscreen(); }
    }

    void MainWindow::FullscreenExitButton_PointerEntered(foundation::IInspectable const&, xaml::Input::PointerRoutedEventArgs const&)
    {
        if (m_windowFullscreenController) { m_windowFullscreenController->HandleFullscreenExitButtonPointerEntered(); }
    }

    void MainWindow::FullscreenExitButton_PointerExited(foundation::IInspectable const&, xaml::Input::PointerRoutedEventArgs const&)
    {
        if (m_windowFullscreenController) { m_windowFullscreenController->HandleFullscreenExitButtonPointerExited(); }
    }


    // XAML DATA
    winrt::event_token MainWindow::PropertyChanged(xaml::Data::PropertyChangedEventHandler const& handler)
    {
        return m_propertyChanged.add(handler);
    }

    void MainWindow::PropertyChanged(winrt::event_token const& token) noexcept
    {
        m_propertyChanged.remove(token);
    }

    int32_t MainWindow::DisplayPageNumber()
    {
        return m_pageNumber;
    }

    void MainWindow::DisplayPageNumber(int32_t value)
    {
        if (m_pageNumber != value)
        {
            m_pageNumber = value;
            m_propertyChanged(*this, xaml::Data::PropertyChangedEventArgs{ L"DisplayPageNumber" });
        }
    }

    int32_t MainWindow::DisplayPageCount()
    {
        return m_pageCounter;
    }

    void MainWindow::DisplayPageCount(int32_t value)
    {
        if (m_pageCounter != value)
        {
            m_pageCounter = value;
            m_propertyChanged(*this, xaml::Data::PropertyChangedEventArgs{ L"DisplayPageCount" });
        }
    }


    // SETTINGS 
    void MainWindow::SettingsButton_Click(
        foundation::IInspectable const&,
        xaml::RoutedEventArgs const&)
    {
        winrt::urPDF::SettingsPage settingsPage;

        settingsPage.BackRequested([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                self->SettingsFrame().Content(nullptr);
                self->SettingsOverlay().Visibility(xaml::Visibility::Collapsed);
                self->MainWindowUI().IsHitTestVisible(true);
            }
        });

        auto applySettings = [](auto const&, auto const&)
        {
            xaml::Application::Current().as<App>()->ApplySettingsToWindows();
        };
        settingsPage.ThemeChanged(applySettings);
        settingsPage.BackdropChanged(applySettings);
        settingsPage.TextSelectionColorChanged(applySettings);
        settingsPage.ImageSelectionChanged(applySettings);

        SettingsFrame().Content(settingsPage);
        SettingsOverlay().Visibility(xaml::Visibility::Visible);
        MainWindowUI().IsHitTestVisible(false);
    }

    void MainWindow::CloseSettings_Click(
        foundation::IInspectable const&,
        xaml::RoutedEventArgs const&)
    {
        SettingsFrame().Content(nullptr);
        SettingsOverlay().Visibility(xaml::Visibility::Collapsed);
        MainWindowUI().IsHitTestVisible(true);
    }

    void MainWindow::LoadSettings()
    {
        if (m_isClosed) { return; }
        auto settings = urpdf::AppSettings::Instance().Get();

        ApplyTheme(winrt::hstring{ urpdf::ToString(settings.theme) });
        ApplyBackdrop(winrt::hstring{ urpdf::ToString(settings.backdrop) });
        ApplyTextSelectionColor(settings.useWindowsAccentColorForTextSelection);
        if (m_pageSelectionController)
        {
            m_pageSelectionController->SetAllowSelectingImages(settings.allowSelectingImages);
            if (!settings.allowSelectingImages)
            {
                for (auto const& [tab, session] : m_openedTabs)
                {
                    if (session) { m_pageSelectionController->ClearPageImageSelection(session); }
                }
            }
        }
        if (!settings.askToSetAsDefaultPdfViewer && m_defaultViewerPromptController)
        {
            m_defaultViewerPromptController->HidePrompt();
        }
        if (auto page = SettingsFrame().Content().try_as<winrt::urPDF::SettingsPage>())
        {
            winrt::get_self<SettingsPage>(page)->LoadSavedSettings();
        }
    }

    void MainWindow::ApplyTextSelectionColor(bool useWindowsAccentColor)
    {
        if (m_pageOverlayController)
        {
            m_pageOverlayController->SetUseWindowsAccentColor(useWindowsAccentColor);
        }
    }

    void MainWindow::ApplyBackdrop(winrt::hstring const& transparencyValue)
    {
        bool useSolidBackground = true;
        if (transparencyValue == L"Mica")
        {
            auto mica = media::MicaBackdrop();
            mica.Kind(backdrops::MicaKind::Base);
            this->SystemBackdrop(mica);
            useSolidBackground = false;
        }
        else if (transparencyValue == L"MicaAlt")
        {
            media::MicaBackdrop backdrop;
            backdrop.Kind(backdrops::MicaKind::BaseAlt);
            SystemBackdrop(backdrop);
            useSolidBackground = false;
        }
        else
        {
            this->SystemBackdrop(nullptr);
            useSolidBackground = true;
        }

        SolidBackgroundLayer().Visibility(useSolidBackground ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        if (m_defaultViewerPromptController)
        {
            m_defaultViewerPromptController->SetUseSolidBackground(useSolidBackground);
        }
    }

    void MainWindow::ApplyTheme(winrt::hstring const& themeName)
    {
        xaml::ElementTheme theme = xaml::ElementTheme::Default;

        if (themeName == L"Light")
        {
            theme = xaml::ElementTheme::Light;
        }
        else if (themeName == L"Dark")
        {
            theme = xaml::ElementTheme::Dark;
        }
        else
        {
            theme = xaml::ElementTheme::Default;
        }

        if (auto rootElement = Content().try_as<FrameworkElement>())
        {
            rootElement.RequestedTheme(theme);
        }

        using winrt::Microsoft::UI::Windowing::TitleBarTheme;
        TitleBarTheme titleBarTheme = TitleBarTheme::UseDefaultAppMode;
        if (theme == xaml::ElementTheme::Light)
        {
            titleBarTheme = TitleBarTheme::Light;
        }
        else if (theme == xaml::ElementTheme::Dark)
        {
            titleBarTheme = TitleBarTheme::Dark;
        }
        AppWindow().TitleBar().PreferredTheme(titleBarTheme);
    }


    // ABOUT
    void MainWindow::AboutButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        MainWindowUI().Visibility(xaml::Visibility::Collapsed);

        RootFrame().Visibility(xaml::Visibility::Visible);
        RootFrame().Navigate(winrt::xaml_typename<winrt::urPDF::AboutPage>());
        if (auto aboutPage = RootFrame().Content().try_as<winrt::urPDF::AboutPage>())
        {
            aboutPage.BackRequested([weakThis = get_weak()](auto const&, auto const&)
            {
                if (auto self = weakThis.get())
                {
                    self->RootFrame().Content(nullptr);
                    self->RootFrame().Visibility(xaml::Visibility::Collapsed);
                    self->MainWindowUI().Visibility(xaml::Visibility::Visible);
                }
            });
        }
    }


    // TABVIEW
    void MainWindow::UpdateTitleBarPassthroughRegions()
    {
        if (m_windowFullscreenController)
        {
            m_windowFullscreenController->UpdateTitleBarPassthroughRegions();
        }
    }

    void MainWindow::TabView_Loaded(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        auto tabView = sender.as<controls::TabView>();
        if (m_createInitialEmptyTab && tabView.TabItems().Size() == 0)
        {
            TabView_AddButtonClick(tabView, nullptr);
        }

        if (m_windowFullscreenController)
        {
            m_windowFullscreenController->AttachMoveSizeObserver();
        }

        m_isTabViewLoaded = true;
        ProcessPendingOpens();
        m_defaultViewerPromptController->SchedulePrompt();
    }

    void MainWindow::TabView_AddButtonClick(foundation::IInspectable const&, foundation::IInspectable const&)
    {
        auto tabView = MainTabView();

        auto newTab = CreateTabItem();

        newTab.Header(winrt::box_value(L"New tab"));
        controls::SymbolIconSource tabIcon;
        tabIcon.Symbol(controls::Symbol::Document);
        newTab.IconSource(tabIcon);

        tabView.TabItems().Append(newTab);

        tabView.SelectedItem(newTab);
    }

    void MainWindow::TabView_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const& args)
    {
        for (auto const& removedItem : args.RemovedItems())
        {
            auto removedTab = removedItem.try_as<controls::TabViewItem>();
            auto removedEntry = m_openedTabs.find(removedTab);
            if (removedEntry != m_openedTabs.end())
            {
                SaveViewState(removedEntry->second);
                m_pageSelectionController->CancelSelectionCopy(removedEntry->second);
                m_documentSearchController->CancelPendingSearchDebounce(removedEntry->second);
            }
        }
        m_pageOverlayController->ClearPageOverlays();
        CancelPendingZoomRender();
        auto tabView = sender.as<controls::TabView>();
        auto currentTab = tabView.SelectedItem().try_as<controls::TabViewItem>();
        auto currentEntry = m_openedTabs.find(currentTab);
        auto session = currentEntry != m_openedTabs.end() ? currentEntry->second : nullptr;

        for (auto const& removedItem : args.RemovedItems())
        {
            auto removedTab = removedItem.try_as<controls::TabViewItem>();
            if (!removedTab)
            {
                continue;
            }

            auto removedEntry = m_openedTabs.find(removedTab);
            if (removedEntry != m_openedTabs.end())
            {
                ReleaseSlotsOutsideRange(removedEntry->second, 0, -1);
            }
        }
        if (session)
        {
            RestoreViewState(session);
            SyncSearchBarToDocument(session);
            return;
        }

        const auto operation = DeferViewStateSave(nullptr);
        m_presentedTab.reset();
        PagesRepeater().ItemsSource(nullptr);
        m_pageRepeaterItems = nullptr;

        EmptyTabDropZone().Visibility(currentTab ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        SyncSearchBarToDocument(nullptr);
        if (!m_isClosed && tabView.TabItems().Size() > 0 && m_windowFullscreenController && m_windowFullscreenController->IsFullscreen())
        {
            m_windowFullscreenController->ExitFullscreen();
        }
        DisplayPageNumber(0);
        DisplayPageCount(0);
        PagesLayout().PageSizes(nullptr);
        m_pendingLayoutViewZoom = 1.0;
        PdfScrollViewer().ChangeView(0.0, 0.0, 1.0f, true);
        FinishViewStateChange(nullptr, operation);
    }

    void MainWindow::TabView_TabCloseRequested(foundation::IInspectable const&, controls::TabViewTabCloseRequestedEventArgs const& args)
    {
        CloseTab(args.Tab());
    }

    bool MainWindow::CanDetachTab(controls::TabViewItem const& tab)
    {
        return CanTransferTab(tab, false);
    }

    bool MainWindow::CanTransferTab(controls::TabViewItem const& tab, bool allowViewRestore)
    {
        if (!tab || m_isClosed) { return false; }

        auto tabView = MainTabView();
        uint32_t index;
        if (!tabView.TabItems().IndexOf(tab, index)) { return false; }
        if (m_isRendering || m_loadingTab) { return false; }

        auto openedTab = m_openedTabs.find(tab);
        if (openedTab == m_openedTabs.end()) { return true; }
        auto const& session = openedTab->second;
        const bool restoringSavedView = allowViewRestore && m_viewRestorePhase != ViewRestorePhase::None && m_pendingLayoutViewSaveTab.lock() == session;
        if (!session->m_layoutLoaded
            || (m_viewStateGuard.IsPending() && m_pendingLayoutViewSaveTab.lock() == session && !restoringSavedView))
        {
            return false;
        }

        if (tabView.SelectedItem() == tab)
        {
            if (restoringSavedView) { return true; }
            return m_presentedTab.lock() == session && m_viewStateGuard.CanSave(session->m_documentId)
                && (session->m_pagecount == 0 || HasViewGeometry(session));
        }
        return true;
    }

    std::shared_ptr<PdfDocumentSession> MainWindow::DetachTab(controls::TabViewItem const& tab)
    {
        return DetachTabForTransfer(tab, false);
    }

    std::shared_ptr<PdfDocumentSession> MainWindow::DetachTabForTransfer(controls::TabViewItem const& tab, bool allowViewRestore)
    {
        if (!CanTransferTab(tab, allowViewRestore)) { return nullptr; }

        auto openedTab = m_openedTabs.find(tab);
        if (openedTab == m_openedTabs.end()) { return nullptr; }
        auto session = openedTab->second;
        auto tabView = MainTabView();
        uint32_t index;
        if (!tabView.TabItems().IndexOf(tab, index)) { return nullptr; }

        if (tabView.SelectedItem() == tab) { SaveViewState(session); }

        m_pageSelectionController->ClearPageTextSelection(session);
        m_pageSelectionController->ClearPageImageSelection(session);
        m_documentSearchController->ResetPendingDocumentSearch(session);
        const auto generation = session->m_renderGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
        for (auto& links : session->m_pageLinks) { links.ResetPending(); }
        for (auto& text : session->m_pageText) { text.ResetPending(); }
        if (m_pendingZoomTab.lock() == session) { CancelPendingZoomRender(); }
        if (m_presentedTab.lock() == session || m_pendingLayoutViewSaveTab.lock() == session)
        {
            CancelPendingViewStateSave();
            m_presentedTab.reset();
        }

        m_pageBitmapCache.ClearDocumentEntries(session->m_documentId);
        m_pageOverlayController->ClearPageOverlays(session->m_documentId);
        ReleaseSlotsOutsideRange(session, 0, -1);
        for (auto& slot : session->m_renderedPages)
        {
            slot = PageSlot{ slot.pdfBounds };
            slot.generation = generation;
        }
        session->m_retainedPageFirst = 0;
        session->m_retainedPageLast = -1;

        m_openedTabs.erase(openedTab);
        tabView.TabItems().RemoveAt(index);
        if (!m_isClosed && tabView.TabItems().Size() > 0 && m_openedTabs.empty() && m_windowFullscreenController && m_windowFullscreenController->IsFullscreen())
        {
            m_windowFullscreenController->ExitFullscreen();
        }
        return session;
    }

    bool MainWindow::DetachEmptyTab(controls::TabViewItem const& tab)
    {
        if (!CanDetachTab(tab) || m_openedTabs.contains(tab)) { return false; }

        auto tabView = MainTabView();
        uint32_t index;
        if (!tabView.TabItems().IndexOf(tab, index)) { return false; }
        if (tabView.SelectedItem() == tab)
        {
            CancelPendingZoomRender();
            CancelPendingViewStateSave();
            m_presentedTab.reset();
        }
        tabView.TabItems().RemoveAt(index);
        return true;
    }

    controls::TabViewItem MainWindow::AttachTab(std::shared_ptr<PdfDocumentSession> const& session, int32_t index,
        controls::TabViewItem const& transferredTab)
    {
        if (m_isClosed || m_isRendering || !session || !session->m_layoutLoaded || !session->m_doc
            || session->m_documentId == 0 || session->m_runtime != m_runtime)
        {
            return nullptr;
        }
        if (std::any_of(m_openedTabs.begin(), m_openedTabs.end(),
            [&](auto const& entry) { return entry.second == session; }))
        {
            return nullptr;
        }

        auto tabView = MainTabView();
        auto items = tabView.TabItems();
        const auto insertionIndex = static_cast<uint32_t>(std::clamp(index, 0, static_cast<int32_t>(items.Size())));

        auto tab = transferredTab ? transferredTab : CreateTabItem();
        uint32_t existingIndex;
        if (items.IndexOf(tab, existingIndex)) { return nullptr; }
        tab.Header(winrt::box_value(session->m_fileName));
        controls::SymbolIconSource icon;
        icon.Symbol(controls::Symbol::Document);
        tab.IconSource(icon);

        SaveViewState(m_presentedTab.lock());
        m_openedTabs.emplace(tab, session);
        try
        {
            items.InsertAt(insertionIndex, tab);
            tabView.SelectedItem(tab);
        }
        catch (...)
        {
            m_openedTabs.erase(tab);
            uint32_t insertedIndex;
            if (items.IndexOf(tab, insertedIndex)) { items.RemoveAt(insertedIndex); }
            throw;
        }
        return tab;
    }

    controls::TabViewItem MainWindow::AttachEmptyTab(controls::TabViewItem const& tab, int32_t index)
    {
        if (!tab || m_isClosed || m_isRendering || m_loadingTab || m_openedTabs.contains(tab) || (m_viewStateGuard.IsPending() && !m_pendingLayoutViewSaveTab.expired() && m_viewRestorePhase == ViewRestorePhase::None))
        {
            return nullptr;
        }
        auto tabView = MainTabView();
        auto items = tabView.TabItems();
        uint32_t existingIndex;
        if (items.IndexOf(tab, existingIndex) || xaml::Application::Current().as<App>()->FindWindowForTab(tab))
        {
            return nullptr;
        }
        const auto insertionIndex = static_cast<uint32_t>(std::clamp(index, 0, static_cast<int32_t>(items.Size())));

        SaveViewState(m_presentedTab.lock());
        try
        {
            items.InsertAt(insertionIndex, tab);
            tabView.SelectedItem(tab);
        }
        catch (...)
        {
            uint32_t insertedIndex;
            if (items.IndexOf(tab, insertedIndex)) { items.RemoveAt(insertedIndex); }
            throw;
        }
        return tab;
    }

    bool MainWindow::CanReceiveTabFrom(MainWindow& source, controls::TabViewItem const& tab)
    {
        if (&source == this || m_isClosed || m_isRendering || m_loadingTab || m_runtime != source.m_runtime || (m_viewStateGuard.IsPending() && !m_pendingLayoutViewSaveTab.expired() && m_viewRestorePhase == ViewRestorePhase::None) || !source.CanTransferTab(tab, true))
        {
            return false;
        }

        auto app = xaml::Application::Current().as<App>();
        auto sourceWindow = app->FindWindowForTab(tab);
        auto destinationWindow = app->FindWindow(AppWindow().Id());
        return sourceWindow && get_self<MainWindow>(sourceWindow) == &source && destinationWindow && get_self<MainWindow>(destinationWindow) == this;
    }

    bool MainWindow::TransferTabFrom(MainWindow& source, controls::TabViewItem const& tab, int32_t index)
    {
        if (!CanReceiveTabFrom(source, tab)) { return false; }
        auto sourceTabView = source.MainTabView();
        uint32_t originalIndex;
        if (!sourceTabView.TabItems().IndexOf(tab, originalIndex)) { return false; }
        auto originalSelection = sourceTabView.SelectedItem();
        const bool isEmptyTab = !source.m_openedTabs.contains(tab);
        std::shared_ptr<PdfDocumentSession> session;
        if (isEmptyTab)
        {
            if (!source.DetachEmptyTab(tab)) { return false; }
        }
        else
        {
            session = source.DetachTabForTransfer(tab, true);
            if (!session) { return false; }
        }

        auto restoreSourceTab = [&]
        {
            if (session) { source.m_openedTabs.emplace(tab, session); }
            try
            {
                sourceTabView.TabItems().InsertAt(originalIndex, tab);
            }
            catch (...)
            {
                if (session) { source.m_openedTabs.erase(tab); }
                throw;
            }
            if (sourceTabView.SelectedItem() != originalSelection)
            {
                source.SaveViewState(source.m_presentedTab.lock());
                sourceTabView.SelectedItem(originalSelection);
            }
        };

        controls::TabViewItem attached{ nullptr };
        try
        {
            if (isEmptyTab)
            {
                auto incoming = CreateTabItem();
                incoming.Header(tab.Header());
                incoming.IconSource(tab.IconSource());
                attached = AttachEmptyTab(incoming, index);
            }
            else { attached = AttachTab(session, index); }
        }
        catch (...)
        {
            restoreSourceTab();
            throw;
        }
        if (!attached)
        {
            restoreSourceTab();
            return false;
        }
        if (source.MainTabView().TabItems().Size() == 0)
        {
            if (m_windowFullscreenController && m_windowFullscreenController->IsPresentationPending())
            {
                m_windowFullscreenController->SetSourceWindowToClose(source.AppWindow().Id());
            }
            else
            {
                xaml::Application::Current().as<App>()->RequestCloseEmptyWindow(source.AppWindow().Id());
            }
        }
        BringToFront();
        return true;
    }

    void MainWindow::TabView_TabDragStarting(controls::TabView const& sender,
        controls::TabViewTabDragStartingEventArgs const& args)
    {
        auto tab = args.Tab();
        auto tabView = MainTabView();
        uint32_t index;
        // Reordering does not transfer document ownership. View-state transfer
        // checks belong at the drop, after the selection has settled.
        if (sender != tabView || !tab || m_isClosed || m_isRendering || m_loadingTab
            || !tabView.TabItems().IndexOf(tab, index))
        {
            args.Cancel(true);
            return;
        }

        TabDragKeyboard.Stop();
        TabDragKeyboard.cancelled = false;
        TabDragKeyboard.tab = tab;
        xaml::Application::Current().as<App>()->RefreshTabDragRegions();
        TabDragKeyboard.hook = SetWindowsHookExW(WH_KEYBOARD, TrackTabDragKey, nullptr, GetCurrentThreadId());
        args.Data().SetData(TabDragProperty, winrt::box_value(true));
        args.Data().Properties().Insert(TabDragProperty, winrt::box_value(true));
        args.Data().RequestedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move);
        POINT cursor{};
        if (GetCursorPos(&cursor))
        {
            const auto position = AppWindow().Position();
            const auto tabPosition = tab.TransformToVisual(sender).TransformPoint({});
            const auto scale = tab.XamlRoot().RasterizationScale();
            const auto firstTab = sender.TabItems().GetAt(0).as<controls::TabViewItem>();
            const auto firstPosition = firstTab.TransformToVisual(sender).TransformPoint({});
            m_tabDragOffset = { cursor.x - position.X - static_cast<int32_t>((tabPosition.X - firstPosition.X) * scale),
                cursor.y - position.Y };
        }
    }

    void MainWindow::TabView_TabDragCompleted(controls::TabView const&, controls::TabViewTabDragCompletedEventArgs const&)
    {
        TabDragKeyboard.Stop();
        TabDragKeyboard.tab = nullptr;
        xaml::Application::Current().as<App>()->RefreshTabDragRegions();
    }

    void MainWindow::TabView_TabStripDragOver(foundation::IInspectable const&, xaml::DragEventArgs const& args)
    {
        auto tab = DraggedTab(args);
        auto source = xaml::Application::Current().as<App>()->FindWindowForTab(tab);
        if (!source) { return; }
        auto sourceWindow = get_self<MainWindow>(source);
        if (sourceWindow == this && IsTabListDrag(args)) { return; }
        args.AcceptedOperation((sourceWindow == this || CanReceiveTabFrom(*sourceWindow, tab))
            ? winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move
            : winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::None);
        args.DragUIOverride().IsCaptionVisible(false);
        args.DragUIOverride().IsGlyphVisible(false);
        args.Handled(true);
    }

    void MainWindow::TabView_TabStripDrop(foundation::IInspectable const&, xaml::DragEventArgs const& args)
    {
        auto tab = DraggedTab(args);
        auto source = xaml::Application::Current().as<App>()->FindWindowForTab(tab);
        if (!source) { return; }
        const bool reordering = get_self<MainWindow>(source) == this;
        if (reordering && IsTabListDrag(args)) { return; }

        auto tabView = MainTabView();
        const auto pointer = args.GetPosition(tabView);
        int32_t index = 0;
        for (auto const& item : tabView.TabItems())
        {
            if (reordering && item == tab) { continue; }
            auto target = item.as<controls::TabViewItem>();
            const auto bounds = target.TransformToVisual(tabView).TransformBounds(
                { 0, 0, static_cast<float>(target.ActualWidth()), static_cast<float>(target.ActualHeight()) });
            if (pointer.X < bounds.X + bounds.Width / 2) { break; }
            ++index;
        }
        bool moved = false;
        if (reordering)
        {
            uint32_t oldIndex;
            auto items = tabView.TabItems();
            if (items.IndexOf(tab, oldIndex))
            {
                const auto newIndex = static_cast<uint32_t>(index);
                if (newIndex != oldIndex)
                {
                    items.RemoveAt(oldIndex);
                    items.InsertAt(newIndex, tab);
                }
                tabView.SelectedItem(tab);
                moved = true;
            }
        }
        else { moved = TransferTabFrom(*get_self<MainWindow>(source), tab, index); }
        args.AcceptedOperation(moved
            ? winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move
            : winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::None);
        args.Handled(true);
    }

    void MainWindow::TabView_TabDroppedOutside(controls::TabView const& sender,
        controls::TabViewTabDroppedOutsideEventArgs const& args)
    {
        if (sender != MainTabView() || TabDragKeyboard.cancelled || (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
            || (GetAsyncKeyState(VK_LBUTTON) & 0x8000)) { return; }
        auto tab = args.Tab();
        if (!CanTransferTab(tab, true)) { return; }

        auto app = xaml::Application::Current().as<App>();
        urpdf::WindowCreationOptions options;
        options.createInitialEmptyTab = false;
        options.deferPresentation = true;
        auto window = app->CreateWindow(options);
        try
        {
            POINT cursor{};
            if (GetCursorPos(&cursor))
            {
                auto nativeWindow = try_as<::IWindowNative>();
                HWND hwnd{};
                WINDOWPLACEMENT placement{};
                placement.length = sizeof(placement);
                RECT normalBounds{};
                if (nativeWindow && SUCCEEDED(nativeWindow->get_WindowHandle(&hwnd))
                    && GetWindowPlacement(hwnd, &placement))
                {
                    normalBounds = placement.rcNormalPosition;
                }

                MONITORINFO monitorInfo{};
                monitorInfo.cbSize = sizeof(monitorInfo);
                if (GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitorInfo))
                {
                    if (const auto bounds = urpdf::ResolveTabTearOutPlacement(normalBounds, monitorInfo.rcWork,
                        cursor, { m_tabDragOffset.X, m_tabDragOffset.Y }))
                    {
                        window.AppWindow().MoveAndResize({ static_cast<int32_t>(bounds->left), static_cast<int32_t>(bounds->top),
                            static_cast<int32_t>(bounds->right - bounds->left), static_cast<int32_t>(bounds->bottom - bounds->top) });
                    }
                }
            }
            auto destination = get_self<MainWindow>(window);
            if (!destination->TransferTabFrom(*this, tab, 0)) { window.Close(); }
            else { destination->ShowPreparedWindow(); }
        }
        catch (...)
        {
            window.Close();
            throw;
        }
    }

    void MainWindow::CloseIfEmpty()
    {
        if (!m_isClosed && !m_isRendering && !m_loadingTab && MainTabView().TabItems().Size() == 0)
        {
            Close();
        }
    }

    void MainWindow::CloseTab(controls::TabViewItem const& tab)
    {
        if (!tab) { return; }

        auto tabView = MainTabView();

        auto openedTab = m_openedTabs.find(tab);
        if (openedTab != m_openedTabs.end())
        {
            if (m_pendingZoomTab.lock() == openedTab->second)
            {
                CancelPendingZoomRender();
            }
            m_pageSelectionController->ClearPageTextSelection(openedTab->second);
            m_pageSelectionController->ClearPageImageSelection(openedTab->second);
            m_documentSearchController->CancelPendingSearchDebounce(openedTab->second);
            openedTab->second->ResetSearchSession();
            openedTab->second->CancelWork();
            m_pageOverlayController->ClearPageOverlays(openedTab->second->m_documentId);
            m_pageBitmapCache.ClearDocumentEntries(openedTab->second->m_documentId);
            m_openedTabs.erase(openedTab);
        }

        uint32_t index;
        if (tabView.TabItems().IndexOf(tab, index))
        {
            tabView.TabItems().RemoveAt(index);
        }

        if (tabView.TabItems().Size() == 0 && !m_isClosed)
        {
            Close();
        }
        else if (!m_isClosed && m_openedTabs.empty() && m_windowFullscreenController && m_windowFullscreenController->IsFullscreen())
        {
            m_windowFullscreenController->ExitFullscreen();
        }
    }

    void MainWindow::EmptyTab_DragOver(foundation::IInspectable const&, xaml::DragEventArgs const& args)
    {
        if (args.DataView().Contains(winrt::Windows::ApplicationModel::DataTransfer::StandardDataFormats::StorageItems()))
        {
            args.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Copy);
            EmptyTabDropHint().Visibility(xaml::Visibility::Visible);
        }
        else
        {
            args.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::None);
        }
    }

    void MainWindow::EmptyTab_DragLeave(foundation::IInspectable const&, xaml::DragEventArgs const&)
    {
        EmptyTabDropHint().Visibility(xaml::Visibility::Collapsed);
    }

    winrt::fire_and_forget MainWindow::EmptyTab_Drop(foundation::IInspectable const&, xaml::DragEventArgs const& args)
    {
        auto strongThis = get_strong();
        auto deferral = args.GetDeferral();
        winrt::weak_ref<controls::TabViewItem> targetTab;
        if (auto selectedTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>()) { targetTab = winrt::make_weak(selectedTab); }
        auto storageItems = co_await args.DataView().GetStorageItemsAsync();

        EmptyTabDropHint().Visibility(xaml::Visibility::Collapsed);
        deferral.Complete();

        for (auto const& item : storageItems)
        {
            auto file = item.try_as<storage::StorageFile>();
            if (file && IsPdfFile(file))
            {
                urpdf::WindowCreationOptions document;
                document.file = file;
                OpenDocument(document, std::exchange(targetTab, {}));
            }
        }
    }


    // FILE OPENING 
    foundation::IAsyncOperation<storage::StorageFile> MainWindow::PickPdfFileAsync()
    {
        pickers::FileOpenPicker filePicker;
        filePicker.FileTypeFilter().Append(L".pdf");

        HWND hwnd;
        this->try_as<::IWindowNative>()->get_WindowHandle(&hwnd);
        filePicker.as<::IInitializeWithWindow>()->Initialize(hwnd);

        co_return co_await filePicker.PickSingleFileAsync();
    }

    winrt::fire_and_forget MainWindow::OpenPdfFileAsync(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        auto selectedTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        winrt::weak_ref<controls::TabViewItem> targetTab;
        if (selectedTab && !m_openedTabs.contains(selectedTab)) { targetTab = winrt::make_weak(selectedTab); }
        auto file = co_await PickPdfFileAsync();
        if (!file || m_isClosed) { co_return; }

        urpdf::WindowCreationOptions document;
        document.file = file;
        OpenDocument(document, targetTab);
    }

    winrt::fire_and_forget MainWindow::OpenPdfInNewWindowAsync(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        winrt::hstring errorMessage;
        try
        {
            auto file = co_await PickPdfFileAsync();
            if (!file || m_isClosed) { co_return; }

            urpdf::WindowCreationOptions options;
            options.file = file;
            auto app = xaml::Application::Current().as<App>();
            app->CreateWindow(options);
        }
        catch (...)
        {
            errorMessage = CurrentOpenErrorMessage();
        }

        if (!errorMessage.empty() && !m_isClosed)
        {
            ShowOpenErrorAsync(errorMessage);
        }
    }

    winrt::fire_and_forget MainWindow::ShowOpenErrorAsync(winrt::hstring message)
    {
        auto strongThis = get_strong();
        if (m_isClosed) { co_return; }

        m_openErrorMessages.push_back(std::move(message));
        if (m_openErrorMessages.size() > 1) { co_return; }

        while (!m_isClosed && !m_openErrorMessages.empty())
        {
            m_openErrorDialog = controls::ContentDialog();
            m_openErrorDialog.XamlRoot(MainWindowUI().XamlRoot());
            m_openErrorDialog.Title(winrt::box_value(L"Couldn't open document"));
            m_openErrorDialog.Content(winrt::box_value(m_openErrorMessages.front()));
            m_openErrorDialog.CloseButtonText(L"OK");
            try
            {
                co_await m_openErrorDialog.ShowAsync();
            }
            catch (winrt::hresult_error const& error)
            {
                if (!m_isClosed) { OutputDebugStringW(error.message().c_str()); }
            }
            m_openErrorDialog = nullptr;
            m_openErrorMessages.pop_front();
        }
        m_openErrorMessages.clear();
    }

    void MainWindow::DefaultPdfViewerPromptDismiss_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_defaultViewerPromptController) { m_defaultViewerPromptController->DismissPrompt(); }
    }

    winrt::fire_and_forget MainWindow::DefaultPdfViewerPromptOpenSettings_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        if (m_defaultViewerPromptController)
        {
            co_await m_defaultViewerPromptController->OpenDefaultAppsSettingsAsync();
        }
    }

    winrt::fire_and_forget MainWindow::OpenPdfPathAsync(PendingDocumentOpen request)
    {
        auto strongThis = get_strong();
        m_isResolvingPendingOpen = true;

        storage::StorageFile file{ nullptr };
        winrt::hstring errorMessage;
        try
        {
            file = co_await storage::StorageFile::GetFileFromPathAsync(request.document.filePath);
            if (!IsPdfFile(file))
            {
                throw winrt::hresult_error(E_INVALIDARG, L"Please select a PDF document.");
            }
        }
        catch (...)
        {
            errorMessage = CurrentOpenErrorMessage();
        }

        m_isResolvingPendingOpen = false;
        if (m_isClosed) { co_return; }
        if (!errorMessage.empty())
        {
            ShowOpenErrorAsync(errorMessage);
        }
        else
        {
            request.document.file = file;
            m_pendingOpens.push_front(std::move(request));
        }
        ProcessPendingOpens();
    }

    void MainWindow::OpenDocument(urpdf::WindowCreationOptions const& document,
        std::optional<winrt::weak_ref<controls::TabViewItem>> targetTab)
    {
        if (m_isClosed || (!document.file && document.filePath.empty())) { return; }
        m_pendingOpens.push_back({ document, std::move(targetTab) });
        ProcessPendingOpens();
    }

    void MainWindow::ProcessPendingOpens()
    {
        while (!m_isClosed && m_isTabViewLoaded && !m_isRendering && !m_loadingTab && !m_isResolvingPendingOpen && !m_pendingOpens.empty())
        {
            auto request = std::move(m_pendingOpens.front());
            m_pendingOpens.pop_front();
            if (request.document.file)
            {
                OpenPdfFileAsync(std::move(request));
            }
            else
            {
                OpenPdfPathAsync(std::move(request));
            }
        }
    }

    void MainWindow::SchedulePendingOpens()
    {
        if (m_isClosed || m_pendingOpensQueued || m_pendingOpens.empty()) { return; }
        m_pendingOpensQueued = DispatcherQueue().TryEnqueue(dispatching::DispatcherQueuePriority::Low,
            [weakThis = get_weak()]
            {
                auto self = weakThis.get();
                if (!self) { return; }
                self->m_pendingOpensQueued = false;
                self->ProcessPendingOpens();
            });
    }

    void MainWindow::PrepareForDeferredPresentation()
    {
        if (m_windowFullscreenController) { m_windowFullscreenController->PrepareForDeferredPresentation(); }
    }

    void MainWindow::ShowPreparedWindow()
    {
        if (m_windowFullscreenController) { m_windowFullscreenController->ShowPreparedWindow(); }
    }

    winrt::fire_and_forget MainWindow::CompleteDeferredPresentation()
    {
        auto lifetime = get_strong();
        if (m_isClosed || !m_windowFullscreenController || !m_windowFullscreenController->IsPresentationPending()) { co_return; }
        try
        {
            co_await media::CompositionTarget::GetCompositorForCurrentThread().RequestCommitAsync();
        }
        catch (winrt::hresult_error const&)
        {
            // Closing the window can dispose its compositor during the await.
            if (m_isClosed) { co_return; }
        }
        if (m_isClosed || !m_windowFullscreenController) { co_return; }
        m_windowFullscreenController->FinishDeferredPresentation();
    }

    void MainWindow::BringToFront()
    {
        if (m_windowFullscreenController) { m_windowFullscreenController->BringToFront(); }
    }

    void MainWindow::OpenPdfFileAsync(PendingDocumentOpen request)
    {
        auto const& file = request.document.file;
        if (!TryAcquireRenderingLock()) { return; }
        winrt::hstring errorMessage;
        try
        {
            auto registration = m_runtime->Work().TryRegister();
            if (!registration)
            {
                ReleaseRenderingLock();
                return;
            }
            const auto openStartedAt = std::chrono::steady_clock::now();
            auto session = std::make_shared<PdfDocumentSession>(m_runtime, winrt::to_string(file.Path()));
            m_loadingTab = session;
            m_loadingTargetTab = std::move(request.targetTab);
            session->m_renderMetrics.openStartedAt = openStartedAt;
            session->m_documentId = xaml::Application::Current().as<App>()->AllocateDocumentId();
            session->m_fileName = file.Name();
            session->m_openedFilePath = file.Path();
            const auto generation = session->m_renderGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
            auto context = session->m_runtime->CloneContext();
            auto weakSession = std::weak_ptr<PdfDocumentSession>(session);
            auto cancelled = m_workCancelled;
            auto dispatcher = DispatcherQueue();
            QueueMuPdfWork(std::move(registration),
                [session = std::move(session), context = std::move(context), cancelled, generation]() mutable
                {
                    DocumentLayoutResult result;
                    if (cancelled->load(std::memory_order_acquire)) { return result; }
                    urpdf::RunDocumentOperation(session->m_documentMutex, session->m_renderGeneration, generation, [&]
                        {
                            if (cancelled->load(std::memory_order_acquire)) { return; }
                            session->OpenDocument();
                            if (cancelled->load(std::memory_order_acquire)) { return; }
                            result.pagecount = urpdf::CountDocumentPages(context.get(), session->m_doc);
                            result.pageBounds = urpdf::CollectPageBounds(context.get(), session->m_doc, result.pagecount);
                        });
                    return result;
                },
                [weakThis = get_weak(), weakSession, cancelled, dispatcher, generation]
                (std::optional<DocumentLayoutResult> result, std::exception_ptr error)
                {
                    auto layout = result ? std::move(*result) : DocumentLayoutResult{};
                    TryPublishResult(dispatcher, cancelled,
                        [weakThis, weakSession, cancelled, generation, layout = std::move(layout), error]() mutable
                        {
                            auto self = weakThis.get();
                            if (!self || cancelled->load(std::memory_order_acquire)) { return; }
                            if (auto session = weakSession.lock())
                            {
                                self->CompleteDocumentOpen(session, generation, layout.pagecount, std::move(layout.pageBounds), error);
                            }
                        });
                });
        }
        catch (...)
        {
            errorMessage = CurrentOpenErrorMessage();
            m_loadingTab.reset();
            m_loadingTargetTab.reset();
            ReleaseRenderingLock();
        }
        if (!errorMessage.empty()) { ShowOpenErrorAsync(errorMessage); }
    }

    void MainWindow::CompleteDocumentOpen(std::shared_ptr<PdfDocumentSession> const& session,
        std::uint64_t generation, int pagecount, std::vector<fz_rect> pageBounds, std::exception_ptr error)
    {
        if (m_isClosed || m_loadingTab != session) { return; }
        m_loadingTab.reset();
        auto requestedTarget = std::exchange(m_loadingTargetTab, std::nullopt);
        if (session->m_renderGeneration.load(std::memory_order_acquire) != generation)
        {
            ReleaseRenderingLock();
            return;
        }
        controls::TabViewItem loadingTabItem{ nullptr };
        winrt::hstring errorMessage;
        try
        {
            if (error) { std::rethrow_exception(error); }
            std::vector<PageSlot> slots(pagecount);
            for (int i = 0; i < pagecount; ++i)
            {
                slots[i].pdfBounds = pageBounds.at(i);
                slots[i].generation = generation;
            }
            session->m_pagecount = pagecount;
            session->m_pageBounds = std::move(pageBounds);
            session->m_renderedPages = std::move(slots);
            session->m_pageLinks.resize(pagecount);
            session->m_pageText.resize(pagecount);
            session->m_layoutLoaded = true;
            const auto previous = m_openedTabs.find(MainTabView().SelectedItem().try_as<controls::TabViewItem>());
            if (previous != m_openedTabs.end())
            {
                m_pageSelectionController->ClearPageTextSelection(previous->second);
                m_pageSelectionController->ClearPageImageSelection(previous->second);
            }

            auto targetTab = requestedTarget
                ? requestedTarget->get()
                : MainTabView().SelectedItem().try_as<controls::TabViewItem>();
            uint32_t targetIndex;
            if (targetTab && (m_openedTabs.contains(targetTab) || !MainTabView().TabItems().IndexOf(targetTab, targetIndex)))
            {
                targetTab = nullptr;
            }
            if (targetTab)
            {
                targetTab.Content(nullptr);
            }
            else
            {
                targetTab = CreateTabItem();
                MainTabView().TabItems().Append(targetTab);
            }
            if (MainTabView().SelectedItem() != targetTab) { MainTabView().SelectedItem(targetTab); }
            loadingTabItem = targetTab;
            SaveViewState(m_presentedTab.lock());
            targetTab.Header(winrt::box_value(session->m_fileName));
            controls::SymbolIconSource tabIcon;
            tabIcon.Symbol(controls::Symbol::Document);
            targetTab.IconSource(tabIcon);
            m_openedTabs[targetTab] = session;
            RestoreViewState(session);
            SyncSearchBarToDocument(session);
            ReleaseRenderingLock();
            if (!m_viewStateGuard.IsPending()) { RenderVisiblePagesAsync(); }
        }
        catch (...)
        {
            errorMessage = CurrentOpenErrorMessage();
            ++session->m_renderGeneration;
            if (loadingTabItem)
            {
                if (MainTabView().TabItems().Size() == 1) { TabView_AddButtonClick(nullptr, nullptr); }
                CloseTab(loadingTabItem);
            }
            ReleaseRenderingLock();
        }
        if (!errorMessage.empty()) { ShowOpenErrorAsync(errorMessage); }
    }


    // PAGE RENDERING
    std::vector<PageRenderRequest> MainWindow::BuildRenderQueue(int32_t pageCount, PageViewRange& viewRange)
    {
        std::vector<PageRenderRequest> renderQueue;
        viewRange = PageViewRange{};
        if (pageCount <= 0)
        {
            return renderQueue;
        }

        auto const& pageRects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(PagesLayout())->PageRects();
        const int32_t knownPages = (std::min)(pageCount, static_cast<int32_t>(pageRects.size()));

        auto scrollViewer = PdfScrollViewer();
        const double zoom = (std::max)(0.01, static_cast<double>(scrollViewer.ZoomFactor()));
        const double repeaterTop = PagesRepeater().ActualOffset().y;
        const double viewportTop = scrollViewer.VerticalOffset() / zoom - repeaterTop;
        const double viewportBottom = (scrollViewer.VerticalOffset() + scrollViewer.ViewportHeight()) / zoom - repeaterTop;

        int32_t firstVisible = -1;
        int32_t lastVisible = -1;
        for (int32_t i = 0; i < knownPages; ++i)
        {
            const auto& rect = pageRects[i];
            if (rect.Y + rect.Height >= viewportTop && rect.Y <= viewportBottom)
            {
                if (firstVisible < 0)
                {
                    firstVisible = i;
                }
                lastVisible = i;
            }
            else if (rect.Y > viewportBottom)
            {
                break;
            }
        }

        if (firstVisible < 0)
        {
            firstVisible = 0;
            for (int32_t i = 0; i < knownPages; ++i)
            {
                if (pageRects[i].Y + pageRects[i].Height >= viewportTop)
                {
                    firstVisible = i;
                    break;
                }
            }
            lastVisible = firstVisible;
        }

        for (int32_t i = firstVisible; i <= lastVisible; ++i)
        {
            renderQueue.push_back(PageRenderRequest{ i, PageRenderPriority::visible, i - firstVisible });
        }

        const int32_t prefetchPages = PrefetchPageCount * (std::max)(1, PagesLayout().ColumnCount());
        for (int32_t distance = 1; distance <= prefetchPages; ++distance)
        {
            if (lastVisible + distance < pageCount)
            {
                renderQueue.push_back(PageRenderRequest{ lastVisible + distance, PageRenderPriority::prefetch, distance });
            }
            if (firstVisible - distance >= 0)
            {
                renderQueue.push_back(PageRenderRequest{ firstVisible - distance, PageRenderPriority::prefetch, distance });
            }
        }

        std::stable_sort(renderQueue.begin(), renderQueue.end(), [](PageRenderRequest const& left, PageRenderRequest const& right)
        {
            if (left.priority != right.priority)
            {
                return left.priority < right.priority;
            }
            return left.distance < right.distance;
        });

        const int32_t retainMargin = prefetchPages + SlotRetainMarginPages;
        viewRange.firstVisible = firstVisible;
        viewRange.lastVisible = lastVisible;
        viewRange.keepFirst = (std::max)(0, firstVisible - retainMargin);
        viewRange.keepLast = (std::min)(pageCount - 1, lastVisible + retainMargin);

        return renderQueue;
    }

    void MainWindow::ReleaseSlotsOutsideRange(std::shared_ptr<PdfDocumentSession> const& session, int32_t keepFirst, int32_t keepLast)
    {
        bool isCurrentTab = false;
        if (auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>())
        {
            auto openedTab = m_openedTabs.find(currentTab);
            isCurrentTab = openedTab != m_openedTabs.end() && openedTab->second == session;
        }

        const int32_t slotCount = static_cast<int32_t>(session->m_renderedPages.size());
        for (int32_t i = 0; i < slotCount; ++i)
        {
            if (i >= keepFirst && i <= keepLast)
            {
                continue;
            }

            auto& slot = session->m_renderedPages[i];
            if (!slot.bitmap && slot.state != PageRenderState::error)
            {
                continue;
            }

            slot.bitmap.reset();
            slot.state = PageRenderState::unloaded;
            slot.renderScaleBucket = 0;

            if (isCurrentTab)
            {
                if (auto element = PagesRepeater().TryGetElement(i))
                {
                    m_pageOverlayController->ConfigurePageElement(element, static_cast<std::size_t>(i));
                }
            }
        }
    }

    void MainWindow::RestoreSlotsFromCache(std::shared_ptr<PdfDocumentSession> const& session)
    {
        const int32_t slotCount = static_cast<int32_t>(session->m_renderedPages.size());
        const int32_t first = (std::max)(0, session->m_retainedPageFirst);
        const int32_t last = (std::min)(slotCount - 1, session->m_retainedPageLast);
        const int rotation = NormalizeRotation(session->m_viewState.rotation);

        for (int32_t i = first; i <= last; ++i)
        {
            const int renderScaleBucket = GetPageRenderScaleBucket(session, i);
            if (renderScaleBucket == 0) { continue; }
            auto& slot = session->m_renderedPages[i];
            if (slot.bitmap)
            {
                if (slot.state == PageRenderState::ready && slot.renderScaleBucket == renderScaleBucket)
                {
                    ++session->m_slotBitmapReuses;
                }
                continue;
            }

            if (auto cachedBitmap = m_pageBitmapCache.TryGetBitmap(PageBitmapCacheKey{ session->m_documentId, i, rotation, renderScaleBucket }))
            {
                ApplyPageBitmap(session, i, *cachedBitmap, renderScaleBucket);
            }
        }
    }

    void MainWindow::AttachDpiObserver()
    {
        if (m_isClosed) { return; }
        auto root = PdfScrollViewer().XamlRoot();
        if (!root || root == m_observedXamlRoot) { return; }

        DetachDpiObserver();
        m_observedXamlRoot = root;
        m_lastRasterizationScale = GetRasterizationScale();
        m_xamlRootChangedRevoker = root.Changed(winrt::auto_revoke, [weakThis = get_weak()](auto const& sender, auto const&)
            {
                if (auto self = weakThis.get())
                {
                    if (self->m_isClosed || sender != self->m_observedXamlRoot) { return; }
                    self->UpdateTitleBarPassthroughRegions();
                    const double scale = sender.RasterizationScale();
                    if (!std::isfinite(scale) || scale <= 0.0 || scale == self->m_lastRasterizationScale) { return; }
                    self->m_lastRasterizationScale = scale;
                    self->RequestDpiRefresh();
                }
            });

        RequestDpiRefresh();
    }

    void MainWindow::DetachDpiObserver()
    {
        m_xamlRootChangedRevoker.revoke();
        m_observedXamlRoot = nullptr;
        if (m_dpiRenderTimer) { m_dpiRenderTimer.Stop(); }
        m_dpiRefreshPending = false;
    }

    void MainWindow::RequestDpiRefresh()
    {
        if (m_isClosed || !m_observedXamlRoot) { return; }
        m_dpiRefreshPending = true;
        m_dpiRenderTimer.Stop();
        m_dpiRenderTimer.Start();
    }

    void MainWindow::ApplyPendingDpiRefresh()
    {
        if (m_isClosed || !m_observedXamlRoot || !m_dpiRefreshPending) { return; }
        if (m_isRendering || m_viewStateGuard.IsPending()) { return; }

        m_dpiRefreshPending = false;
        PdfScrollViewer().UpdateLayout();
        m_pageOverlayController->RefreshRealizedPageOverlays();
        RenderVisiblePagesAsync();
    }

    double MainWindow::GetRasterizationScale()
    {
        auto root = PdfScrollViewer().XamlRoot();
        const double scale = root ? root.RasterizationScale() : 1.0;
        return std::isfinite(scale) && scale > 0.0 ? scale : 1.0;
    }

    int MainWindow::GetPageRenderScaleBucket(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
    {
        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        auto openedTab = m_openedTabs.find(currentTab);
        if (openedTab == m_openedTabs.end() || openedTab->second != session || m_layoutRotation != NormalizeRotation(session->m_viewState.rotation) || pageIndex < 0 || static_cast<std::size_t>(pageIndex) >= session->m_renderedPages.size())
        {
            return 0;
        }

        auto const& rects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(PagesLayout())->PageRects();
        if (static_cast<std::size_t>(pageIndex) >= rects.size()) { return 0; }
        auto const& rect = rects[pageIndex];
        auto const& bounds = session->m_renderedPages[pageIndex].pdfBounds;
        return LimitedPageRenderScaleBucket(bounds, session->m_viewState.rotation, urpdf::PageRenderScale(std::abs(static_cast<double>(bounds.x1) - bounds.x0), std::abs(static_cast<double>(bounds.y1) - bounds.y0), session->m_viewState.rotation, rect.Width, rect.Height, session->m_renderZoom, GetRasterizationScale()));
    }

    bool MainWindow::ApplyPageBitmap(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex, PageBitmap const& bitmap, int renderScaleBucket)
    {
        if (m_isClosed || renderScaleBucket <= 0 || GetPageRenderScaleBucket(session, pageIndex) != renderScaleBucket)
        {
            return false;
        }
        if (pageIndex < 0 || static_cast<std::size_t>(pageIndex) >= session->m_renderedPages.size())
        {
            return false;
        }

        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        if (!currentTab)
        {
            return false;
        }

        auto openedTab = m_openedTabs.find(currentTab);
        if (openedTab == m_openedTabs.end() || openedTab->second != session)
        {
            return false;
        }

        auto& slot = session->m_renderedPages[pageIndex];
        slot.bitmap = bitmap;
        slot.state = PageRenderState::ready;
        slot.renderScaleBucket = renderScaleBucket;
        slot.generation = session->m_renderGeneration.load(std::memory_order_acquire);

        if (auto element = PagesRepeater().TryGetElement(pageIndex))
        {
            m_pageOverlayController->ConfigurePageElement(element, static_cast<std::size_t>(pageIndex));
        }
        return true;
    }

    void MainWindow::RecordPageRenderMetrics(std::shared_ptr<PdfDocumentSession> const& session, PageRenderMetrics const& metrics) noexcept
    {
        auto& documentMetrics = session->m_renderMetrics;
        documentMetrics.lastRenderAttempt = metrics;
        documentMetrics.totalRenderMs += metrics.elapsedMs;
        switch (metrics.status)
        {
        case PageRenderOutcome::applied:
            ++documentMetrics.appliedRenderCount;
            break;
        case PageRenderOutcome::discarded:
            ++documentMetrics.discardedRenderCount;
            break;
        case PageRenderOutcome::error:
            ++documentMetrics.failedRenderCount;
            break;
        }

        if (metrics.pageNumber > 0 && static_cast<std::size_t>(metrics.pageNumber - 1) < session->m_renderedPages.size())
        {
            session->m_renderedPages[metrics.pageNumber - 1].lastRenderMetrics = metrics;
        }
    }

    void MainWindow::RenderVisiblePagesAsync()
    {
        try
        {
            if (m_isClosed || m_isRendering || m_workCancelled->load(std::memory_order_acquire)) { return; }
            if (m_isVisibleRenderRunning)
            {
                return;
            }
            auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
            auto openedTab = m_openedTabs.find(currentTab);
            if (openedTab == m_openedTabs.end()) { return; }
            auto session = openedTab->second;
            const auto generation = session->m_renderGeneration.load(std::memory_order_acquire);
            const int rotation = NormalizeRotation(session->m_viewState.rotation);
            PageViewRange viewRange;
            const auto renderQueue = BuildRenderQueue(session->m_pagecount, viewRange);
            session->m_retainedPageFirst = viewRange.keepFirst;
            session->m_retainedPageLast = viewRange.keepLast;
            ReleaseSlotsOutsideRange(session, viewRange.keepFirst, viewRange.keepLast);
            PageBitmapCacheViewContext viewContext{ session->m_documentId, viewRange.keepFirst, viewRange.keepLast, rotation, {} };
            for (int32_t i = viewRange.keepFirst; i <= viewRange.keepLast; ++i)
            {
                viewContext.renderScaleBuckets.push_back(GetPageRenderScaleBucket(session, i));
            }
            m_pageBitmapCache.SetViewContext(viewContext);
            m_pageBitmapCache.TrimToBudget();

            for (auto const& request : renderQueue)
            {
                const int32_t pageIndex = request.pageIndex;
                if (pageIndex < 0 || static_cast<std::size_t>(pageIndex) >= session->m_renderedPages.size()) { continue; }
                const int bucket = GetPageRenderScaleBucket(session, pageIndex);
                if (bucket == 0) { continue; }
                auto& slot = session->m_renderedPages[pageIndex];
                if (slot.generation == generation && slot.renderScaleBucket == bucket
                    && ((slot.state == PageRenderState::ready && slot.bitmap) || slot.state == PageRenderState::error))
                {
                    if (slot.state == PageRenderState::ready && slot.bitmap) { ++session->m_slotBitmapReuses; }
                    continue;
                }
                const PageBitmapCacheKey key{ session->m_documentId, pageIndex, rotation, bucket };
                if (auto cached = m_pageBitmapCache.TryGetBitmap(key))
                {
                    ApplyPageBitmap(session, pageIndex, *cached, bucket);
                    continue;
                }
                if (slot.IsRequestInFlight(generation, bucket, rotation)) { continue; }
                auto registration = m_runtime->Work().TryRegister();
                if (!registration) { return; }
                PageRenderMetrics metrics;
                metrics.documentId = session->m_documentId;
                metrics.pageNumber = pageIndex + 1;
                metrics.generation = generation;
                metrics.zoom = session->m_renderZoom;
                metrics.renderScale = urpdf::RenderScaleForBucket(bucket);
                metrics.renderScaleBucket = bucket;
                metrics.rotation = rotation;
                if (!slot.bitmap) { slot.state = PageRenderState::loading; }
                slot.requestInFlight = true;
                slot.requestGeneration = generation;
                slot.requestRenderScaleBucket = bucket;
                slot.requestRotation = rotation;
                m_isVisibleRenderRunning = true;
                auto weakSession = std::weak_ptr<PdfDocumentSession>(session);
                try
                {
                    auto context = session->m_runtime->CloneContext();
                    const auto bounds = slot.pdfBounds;
                    auto cancelled = m_workCancelled;
                    auto dispatcher = DispatcherQueue();
                    QueueMuPdfWork(std::move(registration),
                        [session = std::move(session), context = std::move(context), cancelled, metrics, bounds, pageIndex]() mutable
                        {
                            PageRenderResult result;
                            result.metrics = metrics;
                            if (cancelled->load(std::memory_order_acquire)) { return result; }
                            urpdf::RunDocumentOperation(session->m_documentMutex, session->m_renderGeneration, metrics.generation, [&]
                                {
                                    if (cancelled->load(std::memory_order_acquire)) { return; }
                                    const auto start = std::chrono::steady_clock::now();
                                    result.bitmap = RenderPageToSoftwareBitmap(context.get(), session->m_doc, pageIndex,
                                        bounds, metrics.renderScaleBucket, metrics.rotation);
                                    result.metrics.elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                                    result.rendered = true;
                                });
                            result.metrics.bitmapCreated = static_cast<bool>(result.bitmap);
                            if (result.bitmap)
                            {
                                result.metrics.pixelWidth = result.bitmap->source.PixelWidth();
                                result.metrics.pixelHeight = result.bitmap->source.PixelHeight();
                                result.metrics.pixelCount = static_cast<std::uint64_t>(result.metrics.pixelWidth) * result.metrics.pixelHeight;
                                result.metrics.estimatedBufferBytes = result.metrics.pixelCount * 4ull;
                            }
                            return result;
                        },
                        [weakThis = get_weak(), weakSession, cancelled, dispatcher, metrics]
                        (std::optional<PageRenderResult> result, std::exception_ptr error)
                        {
                            PageRenderResult completed;
                            completed.metrics = metrics;
                            if (result) { completed = std::move(*result); }
                            TryPublishResult(dispatcher, cancelled,
                                [weakThis, weakSession, cancelled, completed = std::move(completed), error]
                                {
                                    auto self = weakThis.get();
                                    if (!self || cancelled->load(std::memory_order_acquire)) { return; }
                                    self->CompletePageRender(weakSession, completed.metrics, completed.bitmap, completed.rendered, error);
                                });
                        });
                }
                catch (...)
                {
                    CompletePageRender(weakSession, metrics, std::nullopt, false, std::current_exception(), false);
                }
                return;
            }
        }
        catch (...)
        {
            m_isVisibleRenderRunning = false;
        }
    }

    void MainWindow::CompletePageRender(std::weak_ptr<PdfDocumentSession> const& weakSession, PageRenderMetrics metrics,
        std::optional<SoftwarePageBitmap> const& bitmap, bool rendered, std::exception_ptr error, bool scheduleNext)
    {
        try
        {
            m_isVisibleRenderRunning = false;
            if (m_isClosed) { return; }
            auto session = weakSession.lock();
            const bool belongsToWindow = session && std::any_of(m_openedTabs.begin(), m_openedTabs.end(),
                [&](auto const& entry) { return entry.second == session; });
            if (belongsToWindow && metrics.pageNumber > 0
                && static_cast<std::size_t>(metrics.pageNumber - 1) < session->m_renderedPages.size())
            {
                const int pageIndex = metrics.pageNumber - 1;
                auto& slot = session->m_renderedPages[pageIndex];
                if (slot.IsRequestInFlight(metrics.generation, metrics.renderScaleBucket, metrics.rotation))
                {
                    slot.requestInFlight = false;
                }
                const bool current = session->m_renderGeneration.load(std::memory_order_acquire) == metrics.generation
                    && NormalizeRotation(session->m_viewState.rotation) == metrics.rotation
                    && GetPageRenderScaleBucket(session, pageIndex) == metrics.renderScaleBucket;
                metrics.status = PageRenderOutcome::discarded;
                if (current)
                {
                    try
                    {
                        if (error) { std::rethrow_exception(error); }
                        if (rendered && bitmap)
                        {
                            imaging::WriteableBitmap writeable(bitmap->source.PixelWidth(), bitmap->source.PixelHeight());
                            bitmap->source.CopyToBuffer(writeable.PixelBuffer());
                            writeable.Invalidate();
                            const PageBitmap pageBitmap{ writeable, bitmap->geometry };
                            m_pageBitmapCache.StoreBitmap(PageBitmapCacheKey{ session->m_documentId, pageIndex,
                                metrics.rotation, metrics.renderScaleBucket }, pageBitmap);
                            metrics.status = ApplyPageBitmap(session, pageIndex, pageBitmap, metrics.renderScaleBucket)
                                ? PageRenderOutcome::applied : PageRenderOutcome::discarded;
                        }
                        else if (rendered)
                        {
                            metrics.status = PageRenderOutcome::error;
                        }
                    }
                    catch (...)
                    {
                        metrics.status = PageRenderOutcome::error;
                    }
                    if (metrics.status == PageRenderOutcome::error)
                    {
                        slot.generation = metrics.generation;
                        slot.renderScaleBucket = metrics.renderScaleBucket;
                        slot.state = PageRenderState::error;
                    }
                }
                RecordPageRenderMetrics(session, metrics);
            }
            if (scheduleNext) { RenderVisiblePagesAsync(); }
        }
        catch (...)
        {
            m_isVisibleRenderRunning = false;
        }
    }

    bool MainWindow::TryAcquireRenderingLock()
    {
        if (m_isClosed || m_workCancelled->load(std::memory_order_acquire) || m_isRendering)
        {
            return false;
        }

        SaveViewState(m_presentedTab.lock());
        CancelPendingZoomRender();
        m_isRendering = true;
        UpdateTitleBarPassthroughRegions();
        m_zoomWasEnabled = PdfScrollViewer().ZoomMode() == controls::ZoomMode::Enabled;
        PdfScrollViewer().ZoomMode(controls::ZoomMode::Disabled);
        ZoomInButton().IsEnabled(false);
        ZoomOutButton().IsEnabled(false);
        RotateButton().IsEnabled(false);
        return true;
    }

    void MainWindow::ReleaseRenderingLock()
    {
        if (m_zoomWasEnabled)
        {
            PdfScrollViewer().ZoomMode(controls::ZoomMode::Enabled);
        }
        m_zoomWasEnabled = false;
        m_isRendering = false;
        UpdateTitleBarPassthroughRegions();
        ZoomInButton().IsEnabled(true);
        ZoomOutButton().IsEnabled(true);
        RotateButton().IsEnabled(true);
        if (m_dpiRefreshPending) { RequestDpiRefresh(); }
        SchedulePendingOpens();
    }

    void MainWindow::RebuildPagesContainer(std::shared_ptr<PdfDocumentSession> const& session, std::vector<PageSlot> const& pages, urpdf::ViewStateGuard::Operation operation)
    {
        if (!IsCurrentViewOperation(session, operation)) { return; }
        m_pageOverlayController->ClearPageOverlays();
        m_presentedTab.reset();
        const int currentRotation = session->m_viewState.rotation;
        const bool bookView = session->m_viewState.bookView;

        auto pageSizes = winrt::single_threaded_vector<foundation::Size>();

        const bool swapDimensions = NormalizeRotation(currentRotation) == 90 || NormalizeRotation(currentRotation) == 270;
        constexpr double dipPerPdfPoint = 96.0 / 72.0;

        for (auto const& page : pages)
        {
            const double pdfWidth = std::abs(static_cast<double>(page.pdfBounds.x1 - page.pdfBounds.x0));
            const double pdfHeight = std::abs(static_cast<double>(page.pdfBounds.y1 - page.pdfBounds.y0));
            const double width = (swapDimensions ? pdfHeight : pdfWidth) * dipPerPdfPoint;
            const double height = (swapDimensions ? pdfWidth : pdfHeight) * dipPerPdfPoint;
            pageSizes.Append(foundation::Size{static_cast<float>((std::max)(1.0, width)), static_cast<float>((std::max)(1.0, height))});
        }

        m_layoutRotation = NormalizeRotation(currentRotation);
        PagesLayout().ColumnCount(bookView ? 2 : 1);
        PagesLayout().PageSizes(pageSizes.GetView());

        m_pageRepeaterItems = winrt::single_threaded_observable_vector<foundation::IInspectable>();
        for (size_t i = 0; i < pages.size(); ++i)
        {
            m_pageRepeaterItems.Append(winrt::box_value(static_cast<int32_t>(i)));
        }

        PagesRepeater().ItemsSource(m_pageRepeaterItems);
        PdfScrollViewer().UpdateLayout();
        if (!IsCurrentViewOperation(session, operation)) { return; }
        m_presentedTab = session;

        for (int32_t i = 0; i < static_cast<int32_t>(pages.size()); ++i)
        {
            if (auto element = PagesRepeater().TryGetElement(i))
            {
                m_pageOverlayController->ConfigurePageElement(element, static_cast<std::size_t>(i));
            }
        }
    }

    // DOCUMENT SEARCH
    bool MainWindow::OwnsDocument(std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId) const noexcept
    {
        return session && documentId != 0 && session->m_documentId == documentId
            && std::any_of(m_openedTabs.begin(), m_openedTabs.end(),
                [&](auto const& tab) { return tab.second == session; });
    }

    void MainWindow::SyncSearchBarToDocument(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (m_isClosed) { return; }
        const bool hasDocument = session && session->m_layoutLoaded;
        FitPageSplitButton().IsEnabled(hasDocument);
        FullscreenButton().IsEnabled(hasDocument);
        if (m_documentSearchController)
        {
            m_documentSearchController->SyncSearchBarToDocument(session);
        }
    }

    void MainWindow::SearchButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentSearchController) { m_documentSearchController->HandleSearchButtonClick(); }
    }

    void MainWindow::FindInDocument_Invoked(xaml::Input::KeyboardAccelerator const&,
        xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (m_documentSearchController) { m_documentSearchController->HandleFindInDocumentAccelerator(args); }
    }

    void MainWindow::FindNext_Invoked(xaml::Input::KeyboardAccelerator const&,
        xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (m_documentSearchController) { m_documentSearchController->HandleFindNextAccelerator(args); }
    }

    void MainWindow::FindPrevious_Invoked(xaml::Input::KeyboardAccelerator const&,
        xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (m_documentSearchController) { m_documentSearchController->HandleFindPreviousAccelerator(args); }
    }

    void MainWindow::SearchTextBox_TextChanged(foundation::IInspectable const&, controls::TextChangedEventArgs const&)
    {
        if (m_documentSearchController) { m_documentSearchController->HandleSearchTextChanged(); }
    }

    void MainWindow::SearchTextBox_KeyDown(foundation::IInspectable const&, xaml::Input::KeyRoutedEventArgs const& args)
    {
        if (m_documentSearchController) { m_documentSearchController->HandleSearchTextBoxKeyDown(args); }
    }

    void MainWindow::SearchPreviousButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentSearchController) { m_documentSearchController->HandleSearchPreviousButtonClick(); }
    }

    void MainWindow::SearchNextButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentSearchController) { m_documentSearchController->HandleSearchNextButtonClick(); }
    }

    void MainWindow::SearchCloseButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentSearchController) { m_documentSearchController->HandleSearchCloseButtonClick(); }
    }

    std::shared_ptr<PdfDocumentSession> MainWindow::SelectedPdfDocument()
    {
        if (m_isClosed) { return nullptr; }
        const auto tab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        const auto found = m_openedTabs.find(tab);
        return found != m_openedTabs.end() ? found->second : nullptr;
    }

    void MainWindow::SelectAll()
    {
        if (m_pageSelectionController) { m_pageSelectionController->SelectAll(); }
    }

    bool MainWindow::HasSelection()
    {
        return m_pageSelectionController && m_pageSelectionController->HasSelection();
    }

    bool MainWindow::HasImageSelection()
    {
        return m_pageSelectionController && m_pageSelectionController->HasImageSelection();
    }

    bool MainWindow::CopySelectionText()
    {
        return m_pageSelectionController && m_pageSelectionController->CopySelectionText();
    }

    bool MainWindow::CopySelectedImage()
    {
        return m_pageSelectionController && m_pageSelectionController->CopySelectedImage();
    }

    void MainWindow::PdfScrollViewer_ContextRequested(xaml::UIElement const&, xaml::Input::ContextRequestedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleScrollViewerContextRequested(args); }
    }

    void MainWindow::CopyImageMenuItem_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleCopyImageMenuItemClick(); }
    }

    winrt::fire_and_forget MainWindow::SaveImageAsMenuItem_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        if (!m_pageImageExporter) { co_return; }

        std::shared_ptr<PdfDocumentSession> session;
        std::optional<urpdf::PageImageSelection> selection;
        if (const auto target = m_pageImageExporter->TakeContextMenuTarget())
        {
            session = target->session.lock();
            selection = target->selection;
        }
        else if (auto current = SelectedPdfDocument(); current && current->m_selectedImage)
        {
            session = std::move(current);
            selection = session->m_selectedImage;
        }
        if (!session || !selection) { co_return; }

        try
        {
            const winrt::hstring suggestedName{
                urpdf::SuggestedImageFileName(session->m_fileName, selection->page, selection->imageIndex) };
            auto file = co_await m_pageImageExporter->PickImageSaveFileAsync(suggestedName);
            if (!file || m_isClosed || !m_pageImageExporter) { co_return; }
            m_pageImageExporter->QueueImageSave(session, *selection, std::move(file));
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: could not open save dialog for PDF image.\n");
        }
    }

    void MainWindow::ClearPdfSelection_Invoked(xaml::Input::KeyboardAccelerator const&, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleClearPdfSelectionAccelerator(args); }
    }

    void MainWindow::PdfScrollViewer_Tapped(foundation::IInspectable const&, xaml::Input::TappedRoutedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleScrollViewerTapped(args); }
    }

    void MainWindow::CopyPdfText_Invoked(xaml::Input::KeyboardAccelerator const&, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleCopyPdfTextAccelerator(args); }
    }

    void MainWindow::TextSelectionLayer_PointerEntered(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleTextSelectionLayerPointerEntered(sender, args); }
    }

    void MainWindow::TextSelectionLayer_PointerPressed(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleTextSelectionLayerPointerPressed(sender, args); }
    }

    void MainWindow::TextSelectionLayer_PointerMoved(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleTextSelectionLayerPointerMoved(sender, args); }
    }

    void MainWindow::PageText_PointerMoved(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandlePageTextPointerMoved(sender, args); }
    }

    void MainWindow::PageText_PointerReleased(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandlePageTextPointerReleased(sender, args); }
    }

    void MainWindow::PageText_PointerCanceled(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandlePageTextPointerCanceled(sender, args); }
    }

    void MainWindow::PageText_DoubleTapped(foundation::IInspectable const&, xaml::Input::DoubleTappedRoutedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandlePageTextDoubleTapped(args); }
    }

    void MainWindow::TryRecordFirstVisiblePage(std::shared_ptr<PdfDocumentSession> const& session)
    {
        auto& metrics = session->m_renderMetrics;
        if (!metrics.openStartedAt || metrics.firstPageAttachedMs) { return; }

        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        auto openedTab = m_openedTabs.find(currentTab);
        if (openedTab == m_openedTabs.end() || openedTab->second != session) { return; }

        auto scrollViewer = PdfScrollViewer();
        const double zoom = scrollViewer.ZoomFactor();
        const double viewportWidth = scrollViewer.ViewportWidth();
        const double viewportHeight = scrollViewer.ViewportHeight();
        if (!std::isfinite(zoom) || zoom <= 0.0 || !std::isfinite(viewportWidth) || viewportWidth <= 0.0 || !std::isfinite(viewportHeight) || viewportHeight <= 0.0) { return; }

        auto repeaterOffset = PagesRepeater().ActualOffset();
        const double viewportLeft = scrollViewer.HorizontalOffset() / zoom - repeaterOffset.x;
        const double viewportTop = scrollViewer.VerticalOffset() / zoom - repeaterOffset.y;
        const double viewportRight = viewportLeft + viewportWidth / zoom;
        const double viewportBottom = viewportTop + viewportHeight / zoom;

        auto const& pageRects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(PagesLayout())->PageRects();
        const std::size_t knownPages = (std::min)(pageRects.size(), session->m_renderedPages.size());
        for (std::size_t i = 0; i < knownPages; ++i)
        {
            auto const& rect = pageRects[i];
            if (rect.Y >= viewportBottom) { break; }
            if (rect.Y + rect.Height <= viewportTop || rect.X + rect.Width <= viewportLeft || rect.X >= viewportRight) { continue; }

            auto const& slot = session->m_renderedPages[i];
            if (slot.state != PageRenderState::ready || !slot.bitmap || !slot.bitmap->source || slot.generation != session->m_renderGeneration.load(std::memory_order_acquire)) { continue; }

            const auto parts = TryGetPageElementParts(PagesRepeater().TryGetElement(static_cast<int32_t>(i)));
            if (!parts || parts->image.Source() != slot.bitmap->source) { continue; }

            metrics.firstPageAttachedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - *metrics.openStartedAt).count();
            metrics.firstVisiblePageIndex = static_cast<int32_t>(i);
            return;
        }
    }

    void MainWindow::PagesRepeater_ElementPrepared(foundation::IInspectable const&, controls::ItemsRepeaterElementPreparedEventArgs const& args)
    {
        if (m_pageOverlayController)
        {
            m_pageOverlayController->ConfigurePageElement(args.Element(), static_cast<std::size_t>(args.Index()));
        }
    }

    void MainWindow::PagesRepeater_ElementClearing(foundation::IInspectable const&, controls::ItemsRepeaterElementClearingEventArgs const& args)
    {
        if (m_pageOverlayController)
        {
            m_pageOverlayController->ReleasePageOverlay(args.Element());
        }
    }


    // NAVIGATION
    void MainWindow::ReadViewGeometry(std::shared_ptr<PdfDocumentSession> const& session, std::vector<urpdf::PageRect>& pages, urpdf::ViewportGeometry& viewport)
    {
        auto const& layoutRects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(PagesLayout())->PageRects();
        const std::size_t knownPages = (std::min)(layoutRects.size(), static_cast<std::size_t>((std::max)(session->m_pagecount, 0)));

        pages.clear();
        pages.reserve(knownPages);
        for (std::size_t i = 0; i < knownPages; ++i)
        {
            auto const& rect = layoutRects[i];
            pages.push_back({ rect.X, rect.Y, rect.Width, rect.Height });
        }

        auto scrollViewer = PdfScrollViewer();
        const auto repeaterOffset = PagesRepeater().ActualOffset();
        viewport = {};
        viewport.offsetX = scrollViewer.HorizontalOffset();
        viewport.offsetY = scrollViewer.VerticalOffset();
        viewport.width = scrollViewer.ViewportWidth();
        viewport.height = scrollViewer.ViewportHeight();
        viewport.zoom = scrollViewer.ZoomFactor();
        viewport.contentX = repeaterOffset.x;
        viewport.contentY = repeaterOffset.y;
        viewport.scrollableWidth = scrollViewer.ScrollableWidth();
        viewport.scrollableHeight = scrollViewer.ScrollableHeight();
    }

    std::optional<int32_t> MainWindow::VisiblePageNumber(std::shared_ptr<PdfDocumentSession> const& session)
    {
        std::vector<urpdf::PageRect> pages;
        urpdf::ViewportGeometry viewport;
        ReadViewGeometry(session, pages, viewport);
        return urpdf::CurrentPageNumber(pages, viewport);
    }

    std::optional<urpdf::DocumentViewState> MainWindow::CaptureViewState(std::shared_ptr<PdfDocumentSession> const& session)
    {
        std::vector<urpdf::PageRect> pages;
        urpdf::ViewportGeometry viewport;
        ReadViewGeometry(session, pages, viewport);

        auto state = urpdf::CaptureViewAnchor(pages, viewport);
        if (state)
        {
            state->rotation = session->m_viewState.rotation;
            state->bookView = session->m_viewState.bookView;
        }
        return state;
    }

    void MainWindow::SaveViewState(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session || m_isClosed || !m_viewStateGuard.CanSave(session->m_documentId) || m_presentedTab.lock() != session) { return; }

        const double zoom = PdfScrollViewer().ZoomFactor();
        if (std::isfinite(zoom) && zoom > 0.0)
        {
            session->m_viewState.zoom = zoom;
        }

        if (m_pendingLayoutViewSaveTab.lock() == session || !HasViewGeometry(session))
        {
            return;
        }

        if (auto state = CaptureViewState(session))
        {
            session->m_viewState.anchorPage = state->anchorPage;
            session->m_viewState.anchorX = state->anchorX;
            session->m_viewState.anchorY = state->anchorY;
            session->m_viewState.viewportX = state->viewportX;
            session->m_viewState.viewportY = state->viewportY;
            session->m_hasViewAnchor = true;
        }
    }

    bool MainWindow::HasViewGeometry(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session || m_isClosed || m_presentedTab.lock() != session) { return false; }

        auto layout = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(PagesLayout());
        return session->m_pagecount > 0
            && layout->PageRects().size() == static_cast<std::size_t>(session->m_pagecount)
            && m_layoutRotation == NormalizeRotation(session->m_viewState.rotation)
            && layout->ColumnCount() == (session->m_viewState.bookView ? 2 : 1)
            && PdfScrollViewer().ViewportWidth() > 0.0 && PdfScrollViewer().ViewportHeight() > 0.0;
    }

    void MainWindow::UpdatePageCounter(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session || !m_viewStateGuard.CanSave(session->m_documentId) || !HasViewGeometry(session)) { return; }

        if (auto pageNumber = VisiblePageNumber(session))
        {
            session->m_currentPageIndex = *pageNumber;
            DisplayPageNumber(*pageNumber);
        }
    }

    void MainWindow::RestoreViewState(std::shared_ptr<PdfDocumentSession> const& session)
    {
        auto tab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        auto entry = m_openedTabs.find(tab);
        if (m_isClosed || !session || entry == m_openedTabs.end() || entry->second != session) { return; }

        CancelPendingZoomRender();
        const auto operation = DeferViewStateSave(session);
        m_pendingRestoreState = session->m_viewState;
        m_pendingRestoreHasAnchor = session->m_hasViewAnchor;
        m_viewRestorePhase = ViewRestorePhase::Layout;

        m_pageOverlayController->ClearPageOverlays();
        m_presentedTab.reset();
        PagesRepeater().ItemsSource(nullptr);
        m_pageRepeaterItems = nullptr;
        EmptyTabDropZone().Visibility(xaml::Visibility::Collapsed);
        DisplayPageCount(session->m_pagecount);
        DisplayPageNumber(session->m_pagecount > 0 ? session->m_currentPageIndex : 0);
        FinishViewStateChange(session, operation);
    }

    urpdf::ViewStateGuard::Operation MainWindow::DeferViewStateSave(std::shared_ptr<PdfDocumentSession> const& session)
    {
        CancelPendingViewStateSave();
        m_pendingLayoutViewSaveTab = session;
        return m_viewStateGuard.Begin(session ? session->m_documentId : 0);
    }

    bool MainWindow::IsCurrentViewOperation(std::shared_ptr<PdfDocumentSession> const& session, urpdf::ViewStateGuard::Operation operation)
    {
        if (m_isClosed || !m_viewStateGuard.IsCurrent(operation) || operation.documentId != (session ? session->m_documentId : 0) || m_pendingLayoutViewSaveTab.lock() != session) { return false; }

        auto tab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        auto entry = m_openedTabs.find(tab);
        return session ? entry != m_openedTabs.end() && entry->second == session : entry == m_openedTabs.end();
    }

    void MainWindow::FinishViewStateChange(std::shared_ptr<PdfDocumentSession> const& session, urpdf::ViewStateGuard::Operation operation)
    {
        if (!IsCurrentViewOperation(session, operation)) { return; }
        m_viewOperationReady = true;
        UpdateTitleBarPassthroughRegions();
        QueuePendingViewStateSave();
    }

    void MainWindow::CancelPendingViewStateSave()
    {
        m_viewStateRenderingRevoker.revoke();
        m_viewStateGuard.Cancel();
        m_pendingLayoutViewSaveTab.reset();
        m_pendingLayoutViewOffsetX.reset();
        m_pendingLayoutViewOffsetY.reset();
        m_pendingLayoutViewZoom.reset();
        m_pendingViewSnapshot.reset();
        m_pendingRestoreState.reset();
        m_pendingRestoreHasAnchor = false;
        m_pendingPageFit.reset();
        m_viewRestorePhase = ViewRestorePhase::None;
        m_viewOperationReady = false;
        m_layoutViewSaveQueued = false;
        m_isViewChanging = false;
    }

    void MainWindow::QueuePendingViewStateSave()
    {
        auto session = m_pendingLayoutViewSaveTab.lock();
        const auto operation = m_viewStateGuard.CurrentOperation();
        if (!m_viewOperationReady || m_layoutViewSaveQueued || !IsCurrentViewOperation(session, operation) || (session && !session->m_layoutLoaded)) { return; }

        m_layoutViewSaveQueued = true;
        m_viewStateRenderingRevoker = xaml::Media::CompositionTarget::Rendering(winrt::auto_revoke,
            [weakThis = get_weak(), weakSession = std::weak_ptr<PdfDocumentSession>(session), operation](auto const&, auto const&)
            {
                auto window = weakThis.get();
                if (!window) { return; }
                auto session = weakSession.lock();
                if (!window->IsCurrentViewOperation(session, operation)) { return; }
                window->m_viewStateRenderingRevoker.revoke();
                const bool queued = window->DispatcherQueue().TryEnqueue(dispatching::DispatcherQueuePriority::Low,
                    [weakThis, weakSession, operation]
                    {
                        auto self = weakThis.get();
                        if (!self) { return; }
                        auto session = weakSession.lock();
                        if (!self->IsCurrentViewOperation(session, operation)) { return; }
                        self->m_layoutViewSaveQueued = false;
                        self->AdvanceViewStateChange(session, operation);
                    });
                if (!queued && window->IsCurrentViewOperation(session, operation))
                {
                    window->m_layoutViewSaveQueued = false;
                }
            });
    }

    void MainWindow::AdvanceViewStateChange(std::shared_ptr<PdfDocumentSession> const& session, urpdf::ViewStateGuard::Operation operation)
    {
        if (!IsCurrentViewOperation(session, operation) || !m_viewOperationReady) { return; }
        auto scrollViewer = PdfScrollViewer();

        if (m_viewRestorePhase == ViewRestorePhase::Layout)
        {
            auto const& target = *m_pendingRestoreState;
            session->m_viewState.rotation = NormalizeRotation(target.rotation);
            session->m_viewState.bookView = target.bookView;
            RebuildPagesContainer(session, session->m_renderedPages, operation);
            if (!IsCurrentViewOperation(session, operation)) { return; }
            RestoreSlotsFromCache(session);
            DisplayPageCount(session->m_pagecount);
            if (session->m_pagecount > 0)
            {
                m_pendingRestoreState->anchorPage = std::clamp(target.anchorPage, 1, session->m_pagecount);
            }
            const double zoom = std::isfinite(target.zoom) && target.zoom > 0.0 ? target.zoom : 1.0;
            m_pendingLayoutViewZoom = static_cast<float>(std::clamp(zoom,
                static_cast<double>(scrollViewer.MinZoomFactor()), static_cast<double>(scrollViewer.MaxZoomFactor())));
            m_viewRestorePhase = ViewRestorePhase::Zoom;
            m_pendingViewSnapshot.reset();
            scrollViewer.ChangeView(nullptr, nullptr, static_cast<float>(*m_pendingLayoutViewZoom), true);
            QueuePendingViewStateSave();
            return;
        }

        if (m_isViewChanging || (session && session->m_pagecount > 0 && !HasViewGeometry(session))
            || scrollViewer.ViewportWidth() <= 0.0 || scrollViewer.ViewportHeight() <= 0.0)
        {
            m_pendingViewSnapshot.reset();
            QueuePendingViewStateSave();
            return;
        }
        if (m_pendingLayoutViewZoom && std::abs(scrollViewer.ZoomFactor() - *m_pendingLayoutViewZoom) > 0.001)
        {
            m_pendingViewSnapshot.reset();
            scrollViewer.ChangeView(nullptr, nullptr, static_cast<float>(*m_pendingLayoutViewZoom), true);
            QueuePendingViewStateSave();
            return;
        }

        urpdf::ScrollOffsets restoredOffsets;
        if (m_pendingPageFit && session && session->m_pagecount > 0)
        {
            std::vector<urpdf::PageRect> pages;
            urpdf::ViewportGeometry viewport;
            ReadViewGeometry(session, pages, viewport);
            restoredOffsets = urpdf::CalculatePageFitScrollOffsets(
                pages, viewport, m_pendingPageFit->pageNumber, m_pendingPageFit->bookView).value_or(urpdf::ScrollOffsets{});
        }
        else if (m_pendingRestoreState && m_pendingRestoreHasAnchor && session->m_pagecount > 0)
        {
            std::vector<urpdf::PageRect> pages;
            urpdf::ViewportGeometry viewport;
            ReadViewGeometry(session, pages, viewport);
            restoredOffsets = urpdf::RestoreViewAnchor(*m_pendingRestoreState, pages, viewport).value_or(urpdf::ScrollOffsets{});
        }
        if (m_viewRestorePhase == ViewRestorePhase::Offsets)
        {
            m_pendingLayoutViewOffsetX = restoredOffsets.x;
            m_pendingLayoutViewOffsetY = restoredOffsets.y;
        }

        const double targetX = m_pendingLayoutViewOffsetX ? std::clamp(*m_pendingLayoutViewOffsetX, 0.0, (std::max)(0.0, scrollViewer.ScrollableWidth())) : scrollViewer.HorizontalOffset();
        const double targetY = m_pendingLayoutViewOffsetY ? std::clamp(*m_pendingLayoutViewOffsetY, 0.0, (std::max)(0.0, scrollViewer.ScrollableHeight())) : scrollViewer.VerticalOffset();
        if (std::abs(scrollViewer.HorizontalOffset() - targetX) > 0.5 || std::abs(scrollViewer.VerticalOffset() - targetY) > 0.5)
        {
            m_pendingViewSnapshot.reset();
            scrollViewer.ChangeView(targetX, targetY, nullptr, true);
            QueuePendingViewStateSave();
            return;
        }

        const auto offset = PagesRepeater().ActualOffset();
        const std::array<double, 10> snapshot{
            scrollViewer.HorizontalOffset(), scrollViewer.VerticalOffset(), scrollViewer.ZoomFactor(),
            scrollViewer.ViewportWidth(), scrollViewer.ViewportHeight(), scrollViewer.ScrollableWidth(), scrollViewer.ScrollableHeight(),
            offset.x, offset.y, PagesRepeater().ActualHeight() };
        if (!m_pendingViewSnapshot || *m_pendingViewSnapshot != snapshot)
        {
            m_pendingViewSnapshot = snapshot;
            QueuePendingViewStateSave();
            return;
        }

        if (m_viewRestorePhase == ViewRestorePhase::Zoom)
        {
            m_pendingLayoutViewOffsetX = restoredOffsets.x;
            m_pendingLayoutViewOffsetY = restoredOffsets.y;
            m_viewRestorePhase = ViewRestorePhase::Offsets;
            m_pendingViewSnapshot.reset();
            scrollViewer.ChangeView(restoredOffsets.x, restoredOffsets.y, nullptr, true);
            QueuePendingViewStateSave();
            return;
        }

        if (!m_viewStateGuard.Complete(operation)) { return; }
        m_pendingLayoutViewSaveTab.reset();
        m_pendingLayoutViewOffsetX.reset();
        m_pendingLayoutViewOffsetY.reset();
        m_pendingLayoutViewZoom.reset();
        m_pendingViewSnapshot.reset();
        m_pendingRestoreState.reset();
        m_pendingRestoreHasAnchor = false;
        m_pendingPageFit.reset();
        m_viewRestorePhase = ViewRestorePhase::None;
        m_viewOperationReady = false;
        if (session)
        {
            if (!m_isRendering) { UpdateRenderZoom(session, scrollViewer.ZoomFactor(), false); }
            if (session->m_pagecount == 0)
            {
                session->m_currentPageIndex = 0;
                DisplayPageNumber(0);
            }
            else
            {
                UpdatePageCounter(session);
            }
            SaveViewState(session);
            if (!m_isRendering) { RenderVisiblePagesAsync(); }
        }
        UpdateTitleBarPassthroughRegions();
        if (m_dpiRefreshPending) { RequestDpiRefresh(); }
    }

    void MainWindow::ScrollToPage(int32_t page)
    {
        auto const& pageRects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(PagesLayout())->PageRects();
        if (page < 1 || static_cast<std::size_t>(page) > pageRects.size()) { return; }

        auto scrollViewer = PdfScrollViewer();
        const double zoom = scrollViewer.ZoomFactor();
        if (!std::isfinite(zoom) || zoom <= 0.0) { return; }

        const double pageTop = (pageRects[page - 1].Y + PagesRepeater().ActualOffset().y) * zoom;
        const double targetOffset = std::clamp(pageTop, 0.0, (std::max)(0.0, scrollViewer.ScrollableHeight()));
        scrollViewer.ChangeView(nullptr, targetOffset, nullptr);
    }

    void MainWindow::PageNumberBox_ValueChanged(controls::NumberBox const&, controls::NumberBoxValueChangedEventArgs const& args)
    {
        if (m_viewStateGuard.IsPending()) return;
        if (std::isnan(args.NewValue())) return;

        int32_t newPage = static_cast<int32_t>(std::round(args.NewValue()));

        if (newPage == m_pageNumber) return;

        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();

        if (currentTab && m_openedTabs.find(currentTab) != m_openedTabs.end())
        {
            auto session = m_openedTabs[currentTab];
            int totalPages = session->m_pagecount;

            if (totalPages > 1 && newPage >= 1 && newPage <= totalPages)
            {
                ScrollToPage(newPage);
            }
        }
    }
        
    void MainWindow::NextPageButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        auto button = sender.as<controls::Button>();
        button.IsEnabled(false);

        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();

        if (currentTab && m_openedTabs.find(currentTab) != m_openedTabs.end())
        {
            auto session = m_openedTabs[currentTab];
            int currentPage = session->m_currentPageIndex;
            int totalPages = session->m_pagecount;
            int pagesPerRow = session->m_viewState.bookView ? 2 : 1;
            int totalRows = (totalPages + pagesPerRow - 1) / pagesPerRow;
            int currentRow = (currentPage - 1) / pagesPerRow;

            if (totalRows > 1 && currentRow + 1 < totalRows)
            {
                ScrollToPage((currentRow + 1) * pagesPerRow + 1);
            }
        }
        button.IsEnabled(true);
    }

    void MainWindow::PreviousPageButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        auto button = sender.as<controls::Button>();
        button.IsEnabled(false);

        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();

        if (currentTab && m_openedTabs.find(currentTab) != m_openedTabs.end())
        {
            auto session = m_openedTabs[currentTab];
            int currentPage = session->m_currentPageIndex;
            int totalPages = session->m_pagecount;
            int pagesPerRow = session->m_viewState.bookView ? 2 : 1;
            int totalRows = (totalPages + pagesPerRow - 1) / pagesPerRow;
            int currentRow = (currentPage - 1) / pagesPerRow;

            if (totalRows > 1 && currentRow > 0)
            {
                ScrollToPage((currentRow - 1) * pagesPerRow + 1);
            }
        }
        button.IsEnabled(true);
    }

    void MainWindow::UpdateRenderZoom(std::shared_ptr<PdfDocumentSession> const& session, double zoom, bool isIntermediate)
    {
        const bool zoomChanged = session->m_viewState.zoom != zoom;
        session->m_viewState.zoom = zoom;
        m_pageOverlayController->RefreshRealizedPageOverlays();
        auto pendingTab = m_pendingZoomTab.lock();
        if (zoom == session->m_renderZoom)
        {
            if (pendingTab == session)
            {
                CancelPendingZoomRender();
            }
            return;
        }

        if (zoomChanged || pendingTab != session)
        {
            m_pendingZoomTab = session;
            m_zoomIsIntermediate = isIntermediate;
            m_zoomDebounceElapsed = false;
            m_zoomRenderTimer.Stop();
            m_zoomRenderTimer.Start();
        }
        else if (pendingTab == session)
        {
            m_zoomIsIntermediate = isIntermediate;
            ApplyPendingRenderZoom();
        }
    }

    void MainWindow::ApplyPendingRenderZoom()
    {
        if (!m_zoomDebounceElapsed || m_zoomIsIntermediate) { return; }

        auto session = m_pendingZoomTab.lock();
        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        auto openedTab = m_openedTabs.find(currentTab);
        CancelPendingZoomRender();
        if (m_isRendering || !session || openedTab == m_openedTabs.end() || openedTab->second != session) { return; }

        session->m_renderZoom = session->m_viewState.zoom;
        RenderVisiblePagesAsync();
    }

    void MainWindow::CancelPendingZoomRender()
    {
        if (m_zoomRenderTimer)
        {
            m_zoomRenderTimer.Stop();
        }
        m_pendingZoomTab.reset();
        m_zoomIsIntermediate = false;
        m_zoomDebounceElapsed = false;
    }

    winrt::fire_and_forget MainWindow::PdfScrollViewer_ViewChanged(foundation::IInspectable const& sender, controls::ScrollViewerViewChangedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->ClearLastPageTextClick(); }
        m_isViewChanging = args.IsIntermediate();
        if (m_viewStateGuard.IsPending())
        {
            m_pendingViewSnapshot.reset();
            QueuePendingViewStateSave();
            co_return;
        }
        auto scrollViewer = sender.as<controls::ScrollViewer>();

        const double currentZoom = scrollViewer.ZoomFactor();

        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();

        if (currentTab && m_openedTabs.find(currentTab) != m_openedTabs.end())
        {
            auto session = m_openedTabs[currentTab];
            if (m_presentedTab.lock() != session || !m_viewStateGuard.CanSave(session->m_documentId)) { co_return; }

            TryRecordFirstVisiblePage(session);

            if (!m_isRendering)
            {
                UpdateRenderZoom(session, currentZoom, args.IsIntermediate());
            }

            SaveViewState(session);
            UpdatePageCounter(session);

            if (!m_isRendering)
            {
                RenderVisiblePagesAsync();
            }
            if (m_pageSelectionController)
            {
                m_pageSelectionController->HandleViewChanged();
            }
        }
        co_return;
    }


    // VIEW
    winrt::fire_and_forget MainWindow::RotateButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e)
    {
        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        if (currentTab && m_openedTabs.find(currentTab) != m_openedTabs.end() && !m_isRendering)
        {
            auto session = m_openedTabs[currentTab];

            SaveViewState(session);
            if (m_pageSelectionController)
            {
                m_pageSelectionController->ClearPageTextSelection(session);
                m_pageSelectionController->ClearPageImageSelection(session);
            }
            const auto operation = DeferViewStateSave(session);
            session->m_viewState.rotation += 90;
            if (session->m_viewState.rotation >= 360)
            {
                session->m_viewState.rotation = 0;
            }

            const std::uint64_t generation = session->m_renderGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
            for (auto& slot : session->m_renderedPages)
            {
                slot.bitmap.reset();
                slot.state = PageRenderState::unloaded;
                slot.generation = generation;
            }

            RebuildPagesContainer(session, session->m_renderedPages, operation);
            FinishViewStateChange(session, operation);
            RenderVisiblePagesAsync();
        }
        co_return;
    }

    winrt::fire_and_forget MainWindow::ZoomInButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e)
    {
        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        if (!currentTab || m_openedTabs.find(currentTab) == m_openedTabs.end())
        {
            co_return;
        }

        constexpr float maxZoom = 3.0f;
        constexpr float zoomFactor = 1.1f;
        const float currentZoom = PdfScrollViewer().ZoomFactor();
        const float targetZoom = (std::min)(currentZoom * zoomFactor, maxZoom);

        if (targetZoom <= currentZoom)
        {
            co_return;
        }

        ZoomAroundViewportCenter(PdfScrollViewer(), targetZoom);
    }

    winrt::fire_and_forget MainWindow::ZoomOutButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e)
    {
        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        if (!currentTab || m_openedTabs.find(currentTab) == m_openedTabs.end())
        {
            co_return;
        }

        constexpr float minZoom = 0.5f;
        constexpr float zoomFactor = 1.1f;
        const float currentZoom = PdfScrollViewer().ZoomFactor();
        const float targetZoom = (std::max)(currentZoom / zoomFactor, minZoom);

        if (targetZoom >= currentZoom)
        {
            co_return;
        }

        ZoomAroundViewportCenter(PdfScrollViewer(), targetZoom);
    }

    void MainWindow::UpdateFitPageSplitButtonPresentation()
    {
        const bool fitHorizontally = m_lastPageFitMode == urpdf::PageFitMode::Horizontal;
        FitVerticallyIcon().Visibility(fitHorizontally ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
        FitHorizontallyIcon().Visibility(fitHorizontally ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        const wchar_t* label = fitHorizontally ? L"Fit horizontally" : L"Fit vertically";
        controls::ToolTipService::SetToolTip(FitPageSplitButton(), winrt::box_value(label));
        xaml::Automation::AutomationProperties::SetName(FitPageSplitButton(), label);
    }

    void MainWindow::SyncFitPageSplitButtonVisuals()
    {
        if (m_isClosed) { return; }
        auto splitButton = FitPageSplitButton();
        if (!splitButton) { return; }

        // Work around WinUI SplitButton staying in the Disabled visual state after IsEnabled flips true.
        xaml::VisualStateManager::GoToState(splitButton, splitButton.IsEnabled() ? L"Normal" : L"Disabled", false);

        // Inset SplitButton background grids inside its 1px outer border to match Button's InnerBorderEdge sizing.
        std::vector<xaml::DependencyObject> pending;
        pending.push_back(splitButton);
        while (!pending.empty())
        {
            auto current = pending.back();
            pending.pop_back();
            if (auto grid = current.try_as<controls::Grid>())
            {
                const auto name = grid.Name();
                if (name == L"PrimaryBackgroundGrid")
                {
                    grid.Margin(xaml::Thickness{ 1.0, 1.0, 1.0, 1.0 });
                    grid.CornerRadius(xaml::CornerRadius{ 3.0, 0.0, 0.0, 3.0 });
                }
                else if (name == L"SecondaryBackgroundGrid")
                {
                    grid.Margin(xaml::Thickness{ 0.0, 1.0, 1.0, 1.0 });
                    grid.CornerRadius(xaml::CornerRadius{ 0.0, 3.0, 3.0, 0.0 });
                }
            }
            const int childCount = media::VisualTreeHelper::GetChildrenCount(current);
            for (int i = 0; i < childCount; ++i)
            {
                pending.push_back(media::VisualTreeHelper::GetChild(current, i));
            }
        }
    }

    void MainWindow::ApplyPageFit(urpdf::PageFitMode mode)
    {
        if (m_isClosed || m_isRendering) { return; }
        auto session = SelectedPdfDocument();
        if (!session || !session->m_layoutLoaded || session->m_pagecount <= 0) { return; }
        if (m_viewStateGuard.IsPending() && !m_pendingPageFit) { return; }
        if (!HasViewGeometry(session)) { return; }

        std::vector<urpdf::PageRect> pages;
        urpdf::ViewportGeometry viewport;
        ReadViewGeometry(session, pages, viewport);

        const int currentPage = std::clamp(
            urpdf::CurrentPageNumber(pages, viewport).value_or(session->m_currentPageIndex),
            1, session->m_pagecount);

        auto scrollViewer = PdfScrollViewer();
        const auto fit = urpdf::CalculatePageFitView(
            pages, currentPage, session->m_viewState.bookView, mode,
            viewport.width, viewport.height,
            static_cast<double>(scrollViewer.MinZoomFactor()),
            static_cast<double>(scrollViewer.MaxZoomFactor()));
        if (!fit) { return; }

        CancelPendingZoomRender();
        const auto operation = DeferViewStateSave(session);
        m_pendingPageFit = PendingPageFit{ currentPage, session->m_viewState.bookView };
        m_pendingLayoutViewZoom = static_cast<float>(fit->zoom);
        m_viewRestorePhase = ViewRestorePhase::Zoom;
        m_pendingViewSnapshot.reset();
        scrollViewer.ChangeView(nullptr, nullptr, static_cast<float>(*m_pendingLayoutViewZoom), true);
        FinishViewStateChange(session, operation);
    }

    void MainWindow::FitPageSplitButton_Click(controls::SplitButton const&, controls::SplitButtonClickEventArgs const&)
    {
        ApplyPageFit(m_lastPageFitMode);
    }

    void MainWindow::FitVerticallyMenuItem_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        m_lastPageFitMode = urpdf::PageFitMode::Vertical;
        UpdateFitPageSplitButtonPresentation();
        ApplyPageFit(m_lastPageFitMode);
    }

    void MainWindow::FitHorizontallyMenuItem_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        m_lastPageFitMode = urpdf::PageFitMode::Horizontal;
        UpdateFitPageSplitButtonPresentation();
        ApplyPageFit(m_lastPageFitMode);
    }

    void MainWindow::BookViewButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        std::shared_ptr<PdfDocumentSession> session;

        if (currentTab)
        {
            auto openedTab = m_openedTabs.find(currentTab);
            if (openedTab != m_openedTabs.end())
            {
                session = openedTab->second;
            }
        }

        if (!session)
        {
            return;
        }

        SaveViewState(session);
        session->m_viewState.bookView = !session->m_viewState.bookView;
        if (!session->m_hasViewAnchor)
        {
            session->m_viewState.anchorPage = session->m_currentPageIndex;
            session->m_viewState.anchorX = 0.0;
            session->m_viewState.anchorY = 0.0;
            session->m_viewState.viewportX = 0.0;
            session->m_viewState.viewportY = 0.0;
            session->m_hasViewAnchor = true;
        }
        RestoreViewState(session);
    }

    // PRINT
    winrt::fire_and_forget MainWindow::PrintButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        auto currentTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
        auto tabEntry = currentTab ? m_openedTabs.find(currentTab) : m_openedTabs.end();
        if (tabEntry == m_openedTabs.end())
        {
            co_return;
        }
        auto session = tabEntry->second;

        PrintJobInput input;
        this->try_as<::IWindowNative>()->get_WindowHandle(&input.hwnd);
        input.documentTitle = session->m_fileName;
        input.pageBitmaps.reserve(session->m_renderedPages.size());
        for (auto const& slot : session->m_renderedPages)
        {
            input.pageBitmaps.push_back(slot.bitmap && slot.state == PageRenderState::ready ? slot.bitmap->source : nullptr);
        }

        session.reset();
        try
        {
            if (auto showPrintUIOp = m_printController.StartPrintUi(std::move(input), m_workCancelled))
            {
                co_await showPrintUIOp;
            }
        }
        catch (winrt::hresult_error const&)
        {
            // TODO: printing fails
        }
    }
}
