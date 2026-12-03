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
#include "Controllers/DocumentViewportController.h"
#include "Controllers/PageImageExporter.h"
#include "Controllers/PageSelectionController.h"
#include "Controllers/WindowFullscreenController.h"
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PageOverlayController.h"
#include "Rendering/PageRenderController.h"
#include "Rendering/PdfPageRasterizer.h"
#include "Settings/AppSettings.h"
#include "App.xaml.h"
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
        if (m_documentViewportController) { m_documentViewportController->Shutdown(); }
        if (m_pageSelectionController) { m_pageSelectionController->Shutdown(); }
        if (m_pageImageExporter) { m_pageImageExporter->Shutdown(); }
        if (m_documentSearchController) { m_documentSearchController->Shutdown(); }
        if (m_pageRenderController) { m_pageRenderController->Shutdown(); }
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
        m_printController.Shutdown();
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
                .layoutRotation = [this] { return m_documentViewportController ? m_documentViewportController->LayoutRotation() : 0; },
                .onBeforeClearOverlays = [this](std::uint64_t documentId)
                {
                    if (m_pageSelectionController) { m_pageSelectionController->HandleOverlaysClearing(documentId); }
                },
                .onLinkActivated = [this]
                {
                    if (m_pageSelectionController) { m_pageSelectionController->ClearLastPageTextClick(); }
                },
                .scrollToPage = [this](int32_t page)
                {
                    if (m_documentViewportController) { m_documentViewportController->ScrollToPage(page); }
                },
                .ensurePageText = [this](std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
                {
                    if (m_pageSelectionController) { m_pageSelectionController->EnsurePageText(session, pageIndex); }
                },
                .onPageConfigured = [this](std::shared_ptr<PdfDocumentSession> const& session)
                {
                    if (m_pageRenderController) { m_pageRenderController->TryRecordFirstVisiblePage(session); }
                }
            });

        m_pageRenderController = std::make_unique<PageRenderController>(
            PageRenderController::Host{
                .dispatcher = DispatcherQueue(),
                .pdfScrollViewer = PdfScrollViewer(),
                .pagesRepeater = PagesRepeater(),
                .pagesLayout = PagesLayout(),
                .runtime = m_runtime,
                .workCancelled = m_workCancelled,
                .overlayController = m_pageOverlayController.get(),
                .isClosed = [this] { return m_isClosed; },
                .selectedSession = [this] { return SelectedPdfDocument(); },
                .ownsDocument = [this](std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId)
                {
                    return OwnsDocument(session, documentId);
                },
                .layoutRotation = [this] { return m_documentViewportController ? m_documentViewportController->LayoutRotation() : 0; },
                .isOpeningDocument = [this] { return m_isRendering; },
                .isViewStatePending = [this] { return m_documentViewportController && m_documentViewportController->IsViewStatePending(); },
                .updateTitleBarPassthroughRegions = [this] { UpdateTitleBarPassthroughRegions(); }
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
                    return m_documentViewportController ? m_documentViewportController->VisiblePageNumber(session) : std::nullopt;
                },
                .readViewGeometry = [this](std::shared_ptr<PdfDocumentSession> const& session,
                    std::vector<urpdf::PageRect>& pages, urpdf::ViewportGeometry& viewport)
                {
                    if (m_documentViewportController) { m_documentViewportController->ReadViewGeometry(session, pages, viewport); }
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
                .presentedSession = [this] { return m_documentViewportController ? m_documentViewportController->PresentedSession() : nullptr; },
                .ownsDocument = [this](std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId)
                {
                    return OwnsDocument(session, documentId);
                },
                .isViewStatePending = [this] { return m_documentViewportController && m_documentViewportController->IsViewStatePending(); },
                .getRasterizationScale = [this] { return m_pageRenderController ? m_pageRenderController->GetRasterizationScale() : 1.0; }
            });

        m_documentViewportController = std::make_unique<DocumentViewportController>(
            DocumentViewportController::Host{
                .dispatcher = DispatcherQueue(),
                .pdfScrollViewer = PdfScrollViewer(),
                .pagesRepeater = PagesRepeater(),
                .pagesLayout = PagesLayout(),
                .fitPageSplitButton = FitPageSplitButton(),
                .fitVerticallyIcon = FitVerticallyIcon(),
                .fitHorizontallyIcon = FitHorizontallyIcon(),
                .emptyTabDropZone = EmptyTabDropZone(),
                .overlayController = m_pageOverlayController.get(),
                .renderController = m_pageRenderController.get(),
                .selectionController = m_pageSelectionController.get(),
                .isClosed = [this] { return m_isClosed; },
                .selectedSession = [this] { return SelectedPdfDocument(); },
                .isOpeningDocument = [this] { return m_isRendering; },
                .displayPageNumber = [this] { return m_pageNumber; },
                .setDisplayPageNumber = [this](int32_t value) { DisplayPageNumber(value); },
                .setDisplayPageCount = [this](int32_t value) { DisplayPageCount(value); },
                .updateTitleBarPassthroughRegions = [this] { UpdateTitleBarPassthroughRegions(); }
            });

        PdfScrollViewer().Loaded([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get(); self && self->m_pageRenderController)
            {
                self->m_pageRenderController->AttachDpiObserver();
            }
        });

        PdfScrollViewer().Unloaded([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                if (self->m_pageSelectionController) { self->m_pageSelectionController->HandleScrollViewerUnloaded(); }
                if (self->m_pageRenderController) { self->m_pageRenderController->DetachDpiObserver(); }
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
                m_documentViewportController->SaveViewState(removedEntry->second);
                m_pageSelectionController->CancelSelectionCopy(removedEntry->second);
                m_documentSearchController->CancelPendingSearchDebounce(removedEntry->second);
            }
        }
        m_pageOverlayController->ClearPageOverlays();
        m_pageRenderController->CancelPendingZoomRender();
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
                m_pageRenderController->ReleaseSlotsOutsideRange(removedEntry->second, 0, -1);
            }
        }
        if (session)
        {
            m_documentViewportController->RestoreViewState(session);
            SyncSearchBarToDocument(session);
            return;
        }

        EmptyTabDropZone().Visibility(currentTab ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        SyncSearchBarToDocument(nullptr);
        if (!m_isClosed && tabView.TabItems().Size() > 0 && m_windowFullscreenController && m_windowFullscreenController->IsFullscreen())
        {
            m_windowFullscreenController->ExitFullscreen();
        }
        m_documentViewportController->PresentEmptyView();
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
        return m_documentViewportController
            && m_documentViewportController->CanTransferSession(openedTab->second, tabView.SelectedItem() == tab, allowViewRestore);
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

        if (tabView.SelectedItem() == tab) { m_documentViewportController->SaveViewState(session); }

        m_pageSelectionController->ClearPageTextSelection(session);
        m_pageSelectionController->ClearPageImageSelection(session);
        m_documentSearchController->ResetPendingDocumentSearch(session);
        const auto generation = session->m_renderGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
        for (auto& links : session->m_pageLinks) { links.ResetPending(); }
        for (auto& text : session->m_pageText) { text.ResetPending(); }
        m_pageRenderController->CancelPendingZoomRenderFor(session);
        m_documentViewportController->DetachSessionPresentation(session);

        m_pageRenderController->ClearDocumentCache(session->m_documentId);
        m_pageOverlayController->ClearPageOverlays(session->m_documentId);
        m_pageRenderController->ReleaseSlotsOutsideRange(session, 0, -1);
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
            m_pageRenderController->CancelPendingZoomRender();
            m_documentViewportController->ResetPresentation();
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

        m_documentViewportController->SavePresentedViewState();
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
        if (!tab || m_isClosed || m_isRendering || m_loadingTab || m_openedTabs.contains(tab)
            || (m_documentViewportController && m_documentViewportController->IsBusyWithNonRestoreViewChange()))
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

        m_documentViewportController->SavePresentedViewState();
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
        if (&source == this || m_isClosed || m_isRendering || m_loadingTab || m_runtime != source.m_runtime
            || (m_documentViewportController && m_documentViewportController->IsBusyWithNonRestoreViewChange())
            || !source.CanTransferTab(tab, true))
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
                if (source.m_documentViewportController) { source.m_documentViewportController->SavePresentedViewState(); }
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
            m_pageRenderController->CancelPendingZoomRenderFor(openedTab->second);
            m_pageSelectionController->ClearPageTextSelection(openedTab->second);
            m_pageSelectionController->ClearPageImageSelection(openedTab->second);
            m_documentSearchController->CancelPendingSearchDebounce(openedTab->second);
            openedTab->second->ResetSearchSession();
            openedTab->second->CancelWork();
            m_pageOverlayController->ClearPageOverlays(openedTab->second->m_documentId);
            m_pageRenderController->ClearDocumentCache(openedTab->second->m_documentId);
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
            m_documentViewportController->SavePresentedViewState();
            targetTab.Header(winrt::box_value(session->m_fileName));
            controls::SymbolIconSource tabIcon;
            tabIcon.Symbol(controls::Symbol::Document);
            targetTab.IconSource(tabIcon);
            m_openedTabs[targetTab] = session;
            m_documentViewportController->RestoreViewState(session);
            SyncSearchBarToDocument(session);
            ReleaseRenderingLock();
            if (!m_documentViewportController->IsViewStatePending()) { RenderVisiblePagesAsync(); }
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
    void MainWindow::RenderVisiblePagesAsync()
    {
        if (m_pageRenderController) { m_pageRenderController->RenderVisiblePagesAsync(); }
    }

    bool MainWindow::TryAcquireRenderingLock()
    {
        if (m_isClosed || m_workCancelled->load(std::memory_order_acquire) || m_isRendering)
        {
            return false;
        }

        if (m_documentViewportController) { m_documentViewportController->SavePresentedViewState(); }
        if (m_pageRenderController) { m_pageRenderController->CancelPendingZoomRender(); }
        m_isRendering = true;
        UpdateTitleBarPassthroughRegions();
        if (m_documentViewportController) { m_documentViewportController->SuspendZoomForDocumentOpen(); }
        ZoomInButton().IsEnabled(false);
        ZoomOutButton().IsEnabled(false);
        RotateButton().IsEnabled(false);
        return true;
    }

    void MainWindow::ReleaseRenderingLock()
    {
        if (m_documentViewportController) { m_documentViewportController->ResumeZoomAfterDocumentOpen(); }
        m_isRendering = false;
        UpdateTitleBarPassthroughRegions();
        ZoomInButton().IsEnabled(true);
        ZoomOutButton().IsEnabled(true);
        RotateButton().IsEnabled(true);
        if (m_pageRenderController) { m_pageRenderController->RequestDpiRefreshIfPending(); }
        SchedulePendingOpens();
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
    void MainWindow::PageNumberBox_ValueChanged(controls::NumberBox const&, controls::NumberBoxValueChangedEventArgs const& args)
    {
        if (m_documentViewportController) { m_documentViewportController->HandlePageNumberBoxValueChanged(args); }
    }

    void MainWindow::NextPageButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleNextPageButtonClick(sender.as<controls::Button>()); }
    }

    void MainWindow::PreviousPageButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandlePreviousPageButtonClick(sender.as<controls::Button>()); }
    }

    winrt::fire_and_forget MainWindow::PdfScrollViewer_ViewChanged(foundation::IInspectable const& sender, controls::ScrollViewerViewChangedEventArgs const& args)
    {
        if (m_documentViewportController)
        {
            m_documentViewportController->HandleScrollViewerViewChanged(sender.as<controls::ScrollViewer>(), args);
        }
        co_return;
    }

    // VIEW
    winrt::fire_and_forget MainWindow::RotateButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleRotateButtonClick(); }
        co_return;
    }

    winrt::fire_and_forget MainWindow::ZoomInButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleZoomInButtonClick(); }
        co_return;
    }

    winrt::fire_and_forget MainWindow::ZoomOutButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleZoomOutButtonClick(); }
        co_return;
    }

    void MainWindow::FitPageSplitButton_Click(controls::SplitButton const&, controls::SplitButtonClickEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleFitPageSplitButtonClick(); }
    }

    void MainWindow::FitVerticallyMenuItem_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleFitVerticallyMenuItemClick(); }
    }

    void MainWindow::FitHorizontallyMenuItem_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleFitHorizontallyMenuItemClick(); }
    }

    void MainWindow::BookViewButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleBookViewButtonClick(); }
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
