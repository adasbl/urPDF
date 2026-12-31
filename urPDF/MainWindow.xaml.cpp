#include "pch.h"
#include "Settings/GitHubUpdates.h"

// Corresponding
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

// Project
#include "Controllers/DefaultViewerPromptController.h"
#include "Controllers/DocumentOpenController.h"
#include "Controllers/DocumentSearchController.h"
#include "Controllers/DocumentSidebarController.h"
#include "Controllers/DocumentViewportController.h"
#include "Controllers/PageImageExporter.h"
#include "Controllers/PageSelectionController.h"
#include "Controllers/TabController.h"
#include "Controllers/WindowFullscreenController.h"
#include "Rendering/PageOverlayController.h"
#include "Rendering/PageRenderController.h"
#include "Settings/AppSettings.h"
#include "Settings/BackdropAvailability.h"
#include "App.xaml.h"
#include "SettingsPage.xaml.h"
#include "PrintDialogView.xaml.h"
#include "AboutPage.xaml.h"

// Standard C++
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

// Windows SDK / WinRT
#include <microsoft.ui.xaml.window.h>
#include <shlobj_core.h>
#include <wil/resource.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Microsoft.UI.Composition.SystemBackdrops.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.UI.Xaml.Interop.h>

namespace xaml       = winrt::Microsoft::UI::Xaml;
namespace controls   = winrt::Microsoft::UI::Xaml::Controls;
namespace media      = winrt::Microsoft::UI::Xaml::Media;
namespace backdrops  = winrt::Microsoft::UI::Composition::SystemBackdrops;
namespace foundation = winrt::Windows::Foundation;
namespace storage    = winrt::Windows::Storage;

namespace
{
    // The narrowest toolbar state (ToolbarTiny in MainWindow.xaml) must fit at this width.
    constexpr double MinimumWindowWidth = 450.0;
    constexpr double MinimumWindowHeight = 400.0;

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
        m_sidebar.reset();
        if (m_documentViewportController) { m_documentViewportController->Shutdown(); }
        if (m_pageSelectionController) { m_pageSelectionController->Shutdown(); }
        if (m_pageImageExporter) { m_pageImageExporter->Shutdown(); }
        if (m_documentSearchController) { m_documentSearchController->Shutdown(); }
        if (m_pageRenderController) { m_pageRenderController->Shutdown(); }
        if (m_pageOverlayController) { m_pageOverlayController->Shutdown(); }
        if (m_defaultViewerPromptController) { m_defaultViewerPromptController->Shutdown(); }
        if (m_windowFullscreenController) { m_windowFullscreenController->Shutdown(); }
        m_workCancelled->store(true, std::memory_order_release);
        m_printController.Cancel();
        if (m_documentOpenController) { m_documentOpenController->Shutdown(); }
        if (m_tabController) { m_tabController->Shutdown(); }
        m_runtime.reset();
    }

    MainWindow::MainWindow()
        : MainWindow(urpdf::WindowCreationOptions{})
    {
    }

    MainWindow::MainWindow(urpdf::WindowCreationOptions const& options)
        : m_runtime(xaml::Application::Current().as<App>()->MuPdfRuntime())
    {
        InitializeComponent();

        auto getWindowHandle = [this]() -> HWND
        {
            HWND hwnd{};
            if (auto nativeWindow = try_as<::IWindowNative>(); nativeWindow && SUCCEEDED(nativeWindow->get_WindowHandle(&hwnd)))
            {
                return hwnd;
            }
            return nullptr;
        };

        m_windowFullscreenController = std::make_unique<WindowFullscreenController>(
            WindowFullscreenController::Host{
                .dispatcher = DispatcherQueue(),
                .appWindow = AppWindow(),
                .titleBarRow = TitleBarRow(),
                .appTitleBar = AppTitleBar(),
                .mainTabView = MainTabView(),
                .newTabSplitButton = NewTabSplitButton(),
                .appMenuButton = AppMenuButton(),
                .mainToolbar = MainToolbar(),
                .mainContentBorder = MainContentBorder(),
                .mainWindowUI = MainWindowUI(),
                .fullscreenExitButton = FullscreenExitButton(),
                .fullscreenExitHintBanner = FullscreenExitHintBanner(),
                .documentViewHost = DocumentViewHost(),
                .searchBar = SearchBar(),
                .pdfScrollViewer = PdfScrollViewer(),
                .settingsOverlay = SettingsOverlay(),
                .printOverlay = PrintOverlay(),
                .rootFrame = RootFrame(),
                .getWindowHandle = getWindowHandle,
                .extendsContentIntoTitleBar = [this] { return ExtendsContentIntoTitleBar(); },
                .setTitleBar = [this](xaml::UIElement const& titleBar) { SetTitleBar(titleBar); },
                .activateWindow = [this] { Activate(); },
                .isClosed = [this] { return m_isClosed; },
                .hasActiveDocument = [this]
                {
                    auto session = SelectedPdfDocument();
                    return session && session->m_layoutLoaded;
                },
                .setSidebarFullscreen = [this](bool active) { if (m_sidebar) { m_sidebar->SetFullscreen(active); } },
                .isTabDragging = [] { return TabController::IsTabDragging(); },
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
                .printOverlay = PrintOverlay(),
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
                },
                .onPageResized = [this]
                {
                    if (m_pageRenderController) { m_pageRenderController->RequestTileRefresh(); }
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
                .tileLayerAvailable = true,
                .isClosed = [this] { return m_isClosed; },
                .selectedSession = [this] { return SelectedPdfDocument(); },
                .ownsDocument = [this](std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId)
                {
                    return OwnsDocument(session, documentId);
                },
                .layoutRotation = [this] { return m_documentViewportController ? m_documentViewportController->LayoutRotation() : 0; },
                .isOpeningDocument = [this] { return m_documentOpenController && m_documentOpenController->IsOpeningDocument(); },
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
                .printOverlay = PrintOverlay(),
                .rootFrame = RootFrame(),
                .runtime = m_runtime,
                .workCancelled = m_workCancelled,
                .overlayController = m_pageOverlayController.get(),
                .notifyNavigation = [this] { m_pageRenderController->NotifyNavigation(); },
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
                .getWindowHandle = getWindowHandle
            });

        m_pageSelectionController = std::make_unique<PageSelectionController>(
            PageSelectionController::Host{
                .dispatcher = DispatcherQueue(),
                .pdfScrollViewer = PdfScrollViewer(),
                .pagesRepeater = PagesRepeater(),
                .pagesLayout = PagesLayout(),
                .documentContextMenu = DocumentContextMenu(),
                .documentContextMenuParts = {
                    .copyImage = CopyImageMenuItem(),
                    .saveImageAs = SaveImageAsMenuItem(),
                    .openLink = ContextMenuOpenLinkItem(),
                    .copyLinkAddress = ContextMenuCopyLinkAddressItem(),
                    .goToPage = ContextMenuGoToPageItem(),
                    .copy = ContextMenuCopyItem(),
                    .findSelection = ContextMenuFindSelectionItem(),
                    .selectAll = ContextMenuSelectAllItem(),
                    .copyPageText = ContextMenuCopyPageTextItem(),
                    .copyPageAsImage = ContextMenuCopyPageAsImageItem(),
                    .savePageAsImage = ContextMenuSavePageAsImageItem(),
                    .findInDocument = ContextMenuFindInDocumentItem(),
                    .zoom = ContextMenuZoomItem(),
                    .rotate = ContextMenuRotateItem(),
                    .bookView = ContextMenuBookViewItem(),
                    .print = ContextMenuPrintItem(),
                    .showInFileExplorer = ContextMenuShowInFileExplorerItem(),
                    .copyFilePath = ContextMenuCopyFilePathItem(),
                    .linkSeparator = ContextMenuLinkSeparator(),
                    .textSeparator = ContextMenuTextSeparator(),
                    .pageSeparator = ContextMenuPageSeparator(),
                    .viewSeparator = ContextMenuViewSeparator(),
                    .fileSeparator = ContextMenuFileSeparator(),
                },
                .settingsOverlay = SettingsOverlay(),
                .printOverlay = PrintOverlay(),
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
                .getRasterizationScale = [this] { return m_pageRenderController ? m_pageRenderController->GetRasterizationScale() : 1.0; },
                .scrollToPage = [this](int32_t page)
                {
                    if (m_documentViewportController) { m_documentViewportController->ScrollToPage(page); }
                },
                .notifyNavigation = [this] { m_pageRenderController->NotifyNavigation(); }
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
                .isOpeningDocument = [this] { return m_documentOpenController && m_documentOpenController->IsOpeningDocument(); },
                .displayPageNumber = [this] { return m_pageNumber; },
                .setDisplayPageNumber = [this](int32_t value) { DisplayPageNumber(value); },
                .setDisplayPageCount = [this](int32_t value) { DisplayPageCount(value); },
                .viewSettled = [this] { if (m_sidebar) { m_sidebar->ResumeNavigation(); } },
                .updateTitleBarPassthroughRegions = [this] { UpdateTitleBarPassthroughRegions(); }
            });

        m_sidebar = std::make_unique<DocumentSidebarController>(*m_documentViewportController,
            DocumentSplit(), SidebarToggle(), SidebarTabs(), ThumbnailList(), OutlineTree(), OutlineStatus());

        m_documentOpenController = std::make_unique<DocumentOpenController>(
            DocumentOpenController::Host{
                .dispatcher = DispatcherQueue(),
                .mainWindowUI = MainWindowUI(),
                .runtime = m_runtime,
                .workCancelled = m_workCancelled,
                .viewportController = m_documentViewportController.get(),
                .renderController = m_pageRenderController.get(),
                .tabController = nullptr,
                .isClosed = [this] { return m_isClosed; },
                .getWindowHandle = getWindowHandle,
                .allocateDocumentId = [] { return xaml::Application::Current().as<App>()->AllocateDocumentId(); },
                .updateTitleBarPassthroughRegions = [this] { UpdateTitleBarPassthroughRegions(); },
                .updateDocumentToolbar = [this] { UpdateDocumentToolbar(SelectedPdfDocument()); },
                .showOpenError = [this](winrt::hstring message) { ShowDocumentErrorAsync(std::move(message)); }
            });

        m_tabController = std::make_unique<TabController>(
            TabController::Host{
                .mainTabView = MainTabView(),
                .emptyTabDropZone = EmptyTabDropZone(),
                .emptyTabDropHint = EmptyTabDropHint(),
                .appWindow = AppWindow(),
                .runtime = m_runtime,
                .fullscreenController = m_windowFullscreenController.get(),
                .defaultViewerPromptController = m_defaultViewerPromptController.get(),
                .overlayController = m_pageOverlayController.get(),
                .renderController = m_pageRenderController.get(),
                .searchController = m_documentSearchController.get(),
                .selectionController = m_pageSelectionController.get(),
                .viewportController = m_documentViewportController.get(),
                .openController = m_documentOpenController.get(),
                .createInitialEmptyTab = options.createInitialEmptyTab,
                .isClosed = [this] { return m_isClosed; },
                .getWindowHandle = getWindowHandle,
                .closeWindow = [this] { Close(); },
                .bringToFront = [this] { BringToFront(); },
                .syncSearchBarToDocument = [this](std::shared_ptr<PdfDocumentSession> const& session)
                {
                    SyncSearchBarToDocument(session);
                },
                .clearSidebarCache = [this](std::uint64_t id) { if (m_sidebar) { m_sidebar->ClearDocumentCache(id); } },
                .refreshTabDragRegions = [] { xaml::Application::Current().as<App>()->RefreshTabDragRegions(); },
                .findTabControllerForTab = [](controls::TabViewItem const& tab) -> TabController*
                {
                    auto window = xaml::Application::Current().as<App>()->FindWindowForTab(tab);
                    return window ? get_self<MainWindow>(window)->m_tabController.get() : nullptr;
                },
                .isWindowRegistered = [this]
                {
                    auto window = xaml::Application::Current().as<App>()->FindWindow(AppWindow().Id());
                    return window && get_self<MainWindow>(window) == this;
                },
                .requestCloseEmptyWindow = [](winrt::Microsoft::UI::WindowId windowId)
                {
                    xaml::Application::Current().as<App>()->RequestCloseEmptyWindow(windowId);
                },
                .tearOutTabToNewWindow = [this](controls::TabViewItem const& tab,
                    std::optional<winrt::Windows::Graphics::RectInt32> const& targetBounds)
                {
                    auto app = xaml::Application::Current().as<App>();
                    urpdf::WindowCreationOptions windowOptions;
                    windowOptions.createInitialEmptyTab = false;
                    windowOptions.deferPresentation = true;
                    auto window = app->CreateWindow(windowOptions);
                    try
                    {
                        if (targetBounds)
                        {
                            window.AppWindow().MoveAndResize(*targetBounds);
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
            });
        m_documentOpenController->SetTabController(m_tabController.get());
        m_documentOpenController->QueueInitialDocument(options);

        // ScrollViewer can consume the input and emit only a final ViewChanged.
        // Observe handled events too, so DPI restoration never undoes navigation.
        const auto navigate = [weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get()) { self->m_pageRenderController->NotifyNavigation(); }
        };
        const xaml::Input::PointerEventHandler pointerNavigation{ navigate };
        PdfScrollViewer().AddHandler(xaml::UIElement::PointerWheelChangedEvent(), winrt::box_value(pointerNavigation), true);
        PdfScrollViewer().AddHandler(xaml::UIElement::PointerPressedEvent(), winrt::box_value(pointerNavigation), true);
        PdfScrollViewer().PreviewKeyDown([navigate](auto const& sender, auto const& args)
        {
            using Key = winrt::Windows::System::VirtualKey;
            switch (args.Key())
            {
            case Key::Home: case Key::End: case Key::PageUp: case Key::PageDown:
            case Key::Up: case Key::Down: case Key::Left: case Key::Right: case Key::Space:
                navigate(sender, args);
                break;
            }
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

        RootFrame().Loaded([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                self->ScheduleAboutPageWarmup();
            }
        });

        Closed([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                self->m_aboutBackRequestedRevoker.revoke();
                if (self->m_windowFullscreenController) { self->m_windowFullscreenController->SaveWindowState(); }
                self->ClosePrintOverlay();
                self->ShutdownMuPdfWork();
            }
        });

        Activated([weakThis = get_weak()](auto const&, xaml::WindowActivatedEventArgs const& args)
        {
            auto self = weakThis.get();
            if (!self || self->m_isClosed) { return; }
            if (args.WindowActivationState() == xaml::WindowActivationState::Deactivated)
            {
                self->m_settingsBackdrop.Reset();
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

        ApplyMinimumWindowSize();
        AppWindow().Changed([weakThis = get_weak()](auto const&, winrt::Microsoft::UI::Windowing::AppWindowChangedEventArgs const& args)
        {
            if (auto self = weakThis.get(); self && !self->m_isClosed && (args.DidPresenterChange() || args.DidSizeChange()))
            {
                self->ApplyMinimumWindowSize();
            }
        });

        ExtendsContentIntoTitleBar(true);
        SetTitleBar(AppTitleBar());

        LoadSettings();

        m_windowFullscreenController->Initialize(options.deferPresentation);
    }

    void MainWindow::ApplyMinimumWindowSize()
    {
        auto presenter = AppWindow().Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>();
        HWND hwnd{};
        auto nativeWindow = try_as<::IWindowNative>();
        if (!presenter || !nativeWindow || FAILED(nativeWindow->get_WindowHandle(&hwnd)) || !hwnd) { return; }

        const UINT dpi = GetDpiForWindow(hwnd);
        if (dpi == 0) { return; }
        const double scale = static_cast<double>(dpi) / USER_DEFAULT_SCREEN_DPI;
        const auto width = static_cast<int32_t>(std::ceil(MinimumWindowWidth * scale));
        const auto height = static_cast<int32_t>(std::ceil(MinimumWindowHeight * scale));

        if (const auto current = presenter.PreferredMinimumWidth(); !current || current.Value() != width)
        {
            presenter.PreferredMinimumWidth(width);
        }
        if (const auto current = presenter.PreferredMinimumHeight(); !current || current.Value() != height)
        {
            presenter.PreferredMinimumHeight(height);
        }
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
        if (m_sidebar) { m_sidebar->SetPage(value); }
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
        if (SettingsOverlay().Visibility() == xaml::Visibility::Visible) { return; }
        winrt::urPDF::SettingsPage settingsPage;

        settingsPage.BackRequested([weakThis = get_weak()](auto const&, auto const&)
        {
            if (auto self = weakThis.get())
            {
                self->CloseSettingsOverlay();
            }
        });

        m_settingsFocus = xaml::Input::FocusManager::GetFocusedElement(MainWindowUI().XamlRoot()).try_as<controls::Control>();
        SettingsFrame().Content(settingsPage);
        SettingsOverlay().Visibility(xaml::Visibility::Visible);
        MainWindowUI().IsHitTestVisible(false);
        DocumentHost().IsEnabled(false);
        UpdateTitleBarPassthroughRegions();
    }

    void MainWindow::SettingsOverlay_KeyDown(
        foundation::IInspectable const&, xaml::Input::KeyRoutedEventArgs const& args)
    {
        if (args.Key() == Windows::System::VirtualKey::Escape && !args.Handled())
        {
            args.Handled(true);
            CloseSettingsOverlay();
        }
    }

    bool MainWindow::IsOnSettingsBackdrop(xaml::Input::PointerRoutedEventArgs const& args)
    {
        // A captured pointer can be released over the card or outside the window.
        auto contains = [&args](xaml::FrameworkElement const& element)
        {
            const auto point = args.GetCurrentPoint(element).Position();
            return point.X >= 0 && point.X < element.ActualWidth()
                && point.Y >= 0 && point.Y < element.ActualHeight();
        };
        return contains(SettingsOverlay()) && !contains(SettingsCard());
    }

    void MainWindow::SettingsOverlay_PointerPressed(
        foundation::IInspectable const&, xaml::Input::PointerRoutedEventArgs const& args)
    {
        const auto pointer = args.Pointer();
        if (pointer.PointerDeviceType() == Microsoft::UI::Input::PointerDeviceType::Mouse
            && args.GetCurrentPoint(SettingsOverlay()).Properties().PointerUpdateKind()
                != Microsoft::UI::Input::PointerUpdateKind::LeftButtonPressed) { return; }

        if (m_settingsBackdrop.Press(pointer.PointerId(), IsOnSettingsBackdrop(args)))
        {
            args.Handled(true);
            if (!SettingsOverlay().CapturePointer(pointer)) { m_settingsBackdrop.Reset(); }
        }
    }

    void MainWindow::SettingsOverlay_PointerReleased(
        foundation::IInspectable const&, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (m_settingsBackdrop.Release(args.Pointer().PointerId(), IsOnSettingsBackdrop(args)))
        {
            args.Handled(true);
            CloseSettingsOverlay();
        }
    }

    void MainWindow::SettingsOverlay_PointerCanceled(
        foundation::IInspectable const&, xaml::Input::PointerRoutedEventArgs const& args)
    {
        m_settingsBackdrop.Cancel(args.Pointer().PointerId());
    }

    void MainWindow::CloseSettingsOverlay()
    {
        if (SettingsOverlay().Visibility() != xaml::Visibility::Visible) { return; }

        m_settingsBackdrop.Reset();
        SettingsFrame().Content(nullptr);
        SettingsOverlay().Visibility(xaml::Visibility::Collapsed);
        MainWindowUI().IsHitTestVisible(true);
        DocumentHost().IsEnabled(true);
        if (!m_settingsFocus || !m_settingsFocus.Focus(xaml::FocusState::Programmatic))
        {
            PdfScrollViewer().Focus(xaml::FocusState::Programmatic);
        }
        m_settingsFocus = nullptr;
        UpdateTitleBarPassthroughRegions();
    }

    void MainWindow::LoadSettings()
    {
        if (m_isClosed) { return; }
        auto settings = urpdf::AppSettings::Instance().Get();

        ApplyTheme(winrt::hstring{ urpdf::ToString(settings.theme) });
        ApplyBackdrop(settings.backdrop);
        ApplySelectionColor(settings.useWindowsAccentColorForSelection);
        if (m_pageSelectionController)
        {
            m_pageSelectionController->SetAllowSelectingImages(settings.allowSelectingImages);
            if (!settings.allowSelectingImages && m_tabController)
            {
                m_tabController->ForEachOpenedSession([this](std::shared_ptr<PdfDocumentSession> const& session)
                {
                    m_pageSelectionController->ClearPageImageSelection(session);
                });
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

    void MainWindow::ApplySelectionColor(bool useWindowsAccentColor)
    {
        if (m_pageOverlayController)
        {
            m_pageOverlayController->SetUseWindowsAccentColor(useWindowsAccentColor);
        }
    }

    void MainWindow::RefreshBackdrop()
    {
        if (m_isClosed) { return; }

        auto settings = urpdf::AppSettings::Instance().Get();
        ApplyBackdrop(settings.backdrop);
        if (auto page = SettingsFrame().Content().try_as<winrt::urPDF::SettingsPage>())
        {
            winrt::get_self<SettingsPage>(page)->RefreshBackdropAvailability();
        }
    }

    void MainWindow::ApplyBackdrop(urpdf::Backdrop requestedBackdrop)
    {
        const auto capabilities = xaml::Application::Current().as<App>()->QueryBackdropCapabilities();
        const auto resolved = urpdf::ResolveBackdrop(requestedBackdrop, capabilities);

        if (resolved.effectiveBackdrop == urpdf::Backdrop::Mica)
        {
            auto mica = media::MicaBackdrop();
            mica.Kind(backdrops::MicaKind::Base);
            this->SystemBackdrop(mica);
        }
        else if (resolved.effectiveBackdrop == urpdf::Backdrop::MicaAlt)
        {
            media::MicaBackdrop backdrop;
            backdrop.Kind(backdrops::MicaKind::BaseAlt);
            SystemBackdrop(backdrop);
        }
        else
        {
            this->SystemBackdrop(nullptr);
        }

        SolidBackgroundLayer().Visibility(resolved.useSolidBackground ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        if (m_defaultViewerPromptController)
        {
            m_defaultViewerPromptController->SetUseSolidBackground(resolved.useSolidBackground);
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
    void MainWindow::ScheduleAboutPageWarmup()
    {
        if (m_isClosed || m_aboutPageWarmupQueued || m_aboutPageWarmedUp)
        {
            return;
        }
        auto dispatcher = DispatcherQueue();
        if (!dispatcher)
        {
            return;
        }
        m_aboutPageWarmupQueued = dispatcher.TryEnqueue(
            winrt::Microsoft::UI::Dispatching::DispatcherQueuePriority::Low,
            [weakThis = get_weak()]()
            {
                if (auto self = weakThis.get())
                {
                    self->WarmUpAboutPage();
                }
            });
    }

    void MainWindow::WarmUpAboutPage()
    {
        if (m_isClosed || m_aboutPageWarmedUp || RootFrame().Content() != nullptr)
        {
            return;
        }
        m_aboutPageWarmedUp = true;

        // Realize AboutPage and its WinUI control templates off-screen while idle
        // so the first open plays DrillInNavigationTransitionInfo without a cold-start stall.
        RootFrame().Opacity(0.0);
        auto restoreOpacity = wil::scope_exit([this] { RootFrame().Opacity(1.0); });

        if (RootFrame().Navigate(
            winrt::xaml_typename<winrt::urPDF::AboutPage>(),
            nullptr,
            xaml::Media::Animation::SuppressNavigationTransitionInfo{}))
        {
            RootFrame().UpdateLayout();
            RootFrame().Content(nullptr);
            RootFrame().BackStack().Clear();
        }
    }

    void MainWindow::AboutButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        m_aboutPageWarmedUp = true;
        MainWindowUI().Visibility(xaml::Visibility::Collapsed);

        RootFrame().IsHitTestVisible(true);
        if (!RootFrame().Navigate(
            winrt::xaml_typename<winrt::urPDF::AboutPage>(),
            nullptr,
            xaml::Media::Animation::DrillInNavigationTransitionInfo{}))
        {
            RootFrame().IsHitTestVisible(false);
            MainWindowUI().Visibility(xaml::Visibility::Visible);
            return;
        }
        if (auto aboutPage = RootFrame().Content().try_as<winrt::urPDF::AboutPage>())
        {
            m_aboutBackRequestedRevoker = aboutPage.BackRequested(winrt::auto_revoke,
                [weakThis = get_weak()](auto const&, auto const&)
                {
                    if (auto self = weakThis.get())
                    {
                        self->m_aboutBackRequestedRevoker.revoke();
                        self->RootFrame().Content(nullptr);
                        self->RootFrame().BackStack().Clear();
                        self->RootFrame().IsHitTestVisible(false);
                        self->MainWindowUI().Visibility(xaml::Visibility::Visible);
                    }
                });
        }
    }

    void MainWindow::ExitMenuItem_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        xaml::Application::Current().as<App>()->ExitApplication();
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
        if (m_tabController) { m_tabController->HandleTabViewLoaded(sender.as<controls::TabView>()); }
    }

    void MainWindow::TabView_AddButtonClick(foundation::IInspectable const&, foundation::IInspectable const&)
    {
        if (m_tabController) { m_tabController->HandleAddButtonClick(); }
    }

    void MainWindow::TabView_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const& args)
    {
        if (m_tabController) { m_tabController->HandleSelectionChanged(sender.as<controls::TabView>(), args); }
    }

    void MainWindow::TabView_TabCloseRequested(foundation::IInspectable const&, controls::TabViewTabCloseRequestedEventArgs const& args)
    {
        if (m_tabController) { m_tabController->HandleTabCloseRequested(args); }
    }

    bool MainWindow::CanDetachTab(controls::TabViewItem const& tab)
    {
        return m_tabController && m_tabController->CanDetachTab(tab);
    }

    std::shared_ptr<PdfDocumentSession> MainWindow::DetachTab(controls::TabViewItem const& tab)
    {
        return m_tabController ? m_tabController->DetachTab(tab) : nullptr;
    }

    bool MainWindow::DetachEmptyTab(controls::TabViewItem const& tab)
    {
        return m_tabController && m_tabController->DetachEmptyTab(tab);
    }

    controls::TabViewItem MainWindow::AttachTab(std::shared_ptr<PdfDocumentSession> const& session, int32_t index,
        controls::TabViewItem const& transferredTab)
    {
        return m_tabController ? m_tabController->AttachTab(session, index, transferredTab) : nullptr;
    }

    controls::TabViewItem MainWindow::AttachEmptyTab(controls::TabViewItem const& tab, int32_t index)
    {
        return m_tabController ? m_tabController->AttachEmptyTab(tab, index) : nullptr;
    }

    bool MainWindow::TransferTabFrom(MainWindow& source, controls::TabViewItem const& tab, int32_t index)
    {
        return m_tabController && source.m_tabController
            && m_tabController->TransferTabFrom(*source.m_tabController, tab, index);
    }

    void MainWindow::TabView_TabDragStarting(controls::TabView const& sender,
        controls::TabViewTabDragStartingEventArgs const& args)
    {
        if (m_tabController) { m_tabController->HandleTabDragStarting(sender, args); }
    }

    void MainWindow::TabView_TabDragCompleted(controls::TabView const&, controls::TabViewTabDragCompletedEventArgs const&)
    {
        if (m_tabController) { m_tabController->HandleTabDragCompleted(); }
    }

    void MainWindow::TabView_TabStripDragOver(foundation::IInspectable const&, xaml::DragEventArgs const& args)
    {
        if (m_tabController) { m_tabController->HandleTabStripDragOver(args); }
    }

    void MainWindow::TabView_TabStripDrop(foundation::IInspectable const&, xaml::DragEventArgs const& args)
    {
        if (m_tabController) { m_tabController->HandleTabStripDrop(args); }
    }

    void MainWindow::TabView_TabDroppedOutside(controls::TabView const& sender,
        controls::TabViewTabDroppedOutsideEventArgs const& args)
    {
        if (m_tabController) { m_tabController->HandleTabDroppedOutside(sender, args); }
    }

    void MainWindow::CloseIfEmpty()
    {
        if (m_tabController) { m_tabController->CloseIfEmpty(); }
    }

    void MainWindow::EmptyTab_DragOver(foundation::IInspectable const&, xaml::DragEventArgs const& args)
    {
        if (m_tabController) { m_tabController->HandleEmptyTabDragOver(args); }
    }

    void MainWindow::EmptyTab_DragLeave(foundation::IInspectable const&, xaml::DragEventArgs const&)
    {
        if (m_tabController) { m_tabController->HandleEmptyTabDragLeave(); }
    }

    winrt::fire_and_forget MainWindow::EmptyTab_Drop(foundation::IInspectable const&, xaml::DragEventArgs const& args)
    {
        auto strongThis = get_strong();
        try
        {
            auto deferral = args.GetDeferral();
            auto completeDeferral = wil::scope_exit([deferral]() noexcept
            {
                try { deferral.Complete(); }
                catch (...) {}
            });

            if (m_isClosed) { co_return; }
            winrt::weak_ref<controls::TabViewItem> targetTab;
            if (auto selectedTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>())
            {
                targetTab = winrt::make_weak(selectedTab);
            }
            auto storageItems = co_await args.DataView().GetStorageItemsAsync();
            if (m_isClosed) { co_return; }

            EmptyTabDropHint().Visibility(xaml::Visibility::Collapsed);
            completeDeferral.release();
            try { deferral.Complete(); }
            catch (...) {}

            if (m_tabController && storageItems)
            {
                m_tabController->OpenDroppedStorageItems(storageItems, std::move(targetTab));
            }
        }
        catch (...)
        {
            if (!m_isClosed)
            {
                try { EmptyTabDropHint().Visibility(xaml::Visibility::Collapsed); }
                catch (...) {}
            }
            OutputDebugStringW(L"urPDF: failed to handle dropped files.\n");
        }
    }


    // FILE OPENING
    winrt::fire_and_forget MainWindow::OpenPdfFileAsync(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        try
        {
            if (m_isClosed || !m_documentOpenController) { co_return; }
            winrt::hstring errorMessage;
            try
            {
                auto selectedTab = MainTabView().SelectedItem().try_as<controls::TabViewItem>();
                winrt::weak_ref<controls::TabViewItem> targetTab;
                if (selectedTab && m_tabController && !m_tabController->HasOpenedTab(selectedTab))
                {
                    targetTab = winrt::make_weak(selectedTab);
                }
                auto file = co_await m_documentOpenController->PickPdfFileAsync();
                if (!file || m_isClosed) { co_return; }

                urpdf::WindowCreationOptions document;
                document.file = file;
                OpenDocument(document, targetTab);
            }
            catch (...)
            {
                errorMessage = CurrentDocumentErrorMessage();
            }

            if (!errorMessage.empty() && !m_isClosed)
            {
                ShowDocumentErrorAsync(errorMessage);
            }
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: failed to open PDF file.\n");
        }
    }

    winrt::fire_and_forget MainWindow::OpenPdfInNewWindowAsync(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        try
        {
            if (m_isClosed || !m_documentOpenController) { co_return; }
            winrt::hstring errorMessage;
            try
            {
                auto file = co_await m_documentOpenController->PickPdfFileAsync();
                if (!file || m_isClosed) { co_return; }

                urpdf::WindowCreationOptions options;
                options.file = file;
                auto app = xaml::Application::Current().as<App>();
                app->CreateWindow(options);
            }
            catch (...)
            {
                errorMessage = CurrentDocumentErrorMessage();
            }

            if (!errorMessage.empty() && !m_isClosed)
            {
                ShowDocumentErrorAsync(errorMessage);
            }
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: failed to open PDF file in a new window.\n");
        }
    }

    winrt::fire_and_forget MainWindow::ShowDocumentErrorAsync(winrt::hstring message, winrt::hstring title)
    {
        auto strongThis = get_strong();
        try
        {
            if (m_isClosed || !m_documentOpenController
                || !m_documentOpenController->QueueDocumentError(std::move(title), std::move(message)))
            {
                co_return;
            }

            auto clearQueue = wil::scope_exit([this]() noexcept
            {
                try
                {
                    if (m_documentOpenController) { m_documentOpenController->ClearDocumentErrorQueue(); }
                }
                catch (...) {}
            });

            while (!m_isClosed && m_documentOpenController)
            {
                try
                {
                    auto dialog = m_documentOpenController->PrepareNextDocumentErrorDialog();
                    if (!dialog) { break; }
                    co_await dialog.ShowAsync();
                }
                catch (winrt::hresult_error const& error)
                {
                    if (!m_isClosed) { OutputDebugStringW(error.message().c_str()); }
                }
                catch (...)
                {
                    if (!m_isClosed) { OutputDebugStringW(L"urPDF: failed to show document error dialog.\n"); }
                }
                if (m_documentOpenController) { m_documentOpenController->FinishDocumentErrorDialog(); }
            }
        }
        catch (...)
        {
            if (!m_isClosed) { OutputDebugStringW(L"urPDF: failed to queue document error dialog.\n"); }
        }
    }

    void MainWindow::DefaultPdfViewerPromptDismiss_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_defaultViewerPromptController) { m_defaultViewerPromptController->DismissPrompt(); }
    }

    winrt::fire_and_forget MainWindow::DefaultPdfViewerPromptOpenSettings_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        try
        {
            if (!m_isClosed && m_defaultViewerPromptController)
            {
                co_await m_defaultViewerPromptController->OpenDefaultAppsSettingsAsync();
            }
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: failed to open Windows Default Apps settings.\n");
        }
    }

    void MainWindow::OpenDocument(urpdf::WindowCreationOptions const& document,
        std::optional<winrt::weak_ref<controls::TabViewItem>> targetTab)
    {
        if (m_documentOpenController) { m_documentOpenController->OpenDocument(document, std::move(targetTab)); }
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
        try
        {
            if (m_isClosed || !m_windowFullscreenController || !m_windowFullscreenController->IsPresentationPending()) { co_return; }
            try
            {
                co_await media::CompositionTarget::GetCompositorForCurrentThread().RequestCommitAsync();
            }
            catch (...)
            {
                // Closing the window can dispose its compositor during the await.
                if (m_isClosed) { co_return; }
            }
            if (m_isClosed || !m_windowFullscreenController) { co_return; }
            m_windowFullscreenController->FinishDeferredPresentation();
        }
        catch (...)
        {
            if (!m_isClosed) { OutputDebugStringW(L"urPDF: failed to complete deferred window presentation.\n"); }
        }
    }

    void MainWindow::BringToFront()
    {
        if (m_windowFullscreenController) { m_windowFullscreenController->BringToFront(); }
    }


    // PAGE RENDERING
    void MainWindow::RenderVisiblePagesAsync()
    {
        if (m_pageRenderController) { m_pageRenderController->RenderVisiblePagesAsync(); }
    }

    // DOCUMENT SEARCH
    bool MainWindow::OwnsDocument(std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId) const noexcept
    {
        return m_tabController && m_tabController->OwnsDocument(session, documentId);
    }

    void MainWindow::SyncSearchBarToDocument(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (m_isClosed) { return; }
        UpdateDocumentToolbar(session);
        if (m_documentSearchController)
        {
            m_documentSearchController->SyncSearchBarToDocument(session);
        }
    }

    void MainWindow::UpdateDocumentToolbar(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (m_isClosed) { return; }
        const bool hasDocument = session && session->m_layoutLoaded;
        if (m_sidebar) { m_sidebar->SetDocument(hasDocument ? session : nullptr); }
        const bool canZoomOrRotate = hasDocument && !m_documentOpenController->IsOpeningDocument();
        PreviousPageButton().IsEnabled(hasDocument);
        NextPageButton().IsEnabled(hasDocument);
        PageNumberBox().IsEnabled(hasDocument);
        ZoomInButton().IsEnabled(canZoomOrRotate);
        ZoomOutButton().IsEnabled(canZoomOrRotate);
        RotateButton().IsEnabled(canZoomOrRotate);
        BookViewButton().IsEnabled(hasDocument);
        FitPageSplitButton().IsEnabled(hasDocument);
        FullscreenButton().IsEnabled(hasDocument);
        PrintButton().IsEnabled(hasDocument && session->m_pagecount > 0 && !m_printController.IsActive()
            && PrintOverlay().Visibility() != xaml::Visibility::Visible);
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
        return m_tabController ? m_tabController->SelectedSession() : nullptr;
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

    void MainWindow::ContextMenuCopy_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleContextMenuCopyClick(); }
    }

    void MainWindow::ContextMenuFindSelection_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleContextMenuFindSelectionClick(); }
    }

    void MainWindow::ContextMenuSelectAll_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleContextMenuSelectAllClick(); }
    }

    void MainWindow::ContextMenuOpenLink_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleContextMenuOpenLinkClick(); }
    }

    void MainWindow::ContextMenuCopyLinkAddress_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleContextMenuCopyLinkAddressClick(); }
    }

    void MainWindow::ContextMenuGoToPage_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleContextMenuGoToPageClick(); }
    }

    void MainWindow::ContextMenuCopyPageText_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleContextMenuCopyPageTextClick(); }
    }

    void MainWindow::ContextMenuCopyPageAsImage_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (!m_pageSelectionController || !m_pageImageExporter) { return; }
        const auto session = m_pageSelectionController->ContextMenuSession();
        const auto page = m_pageSelectionController->ContextMenuPage();
        if (session && page) { m_pageImageExporter->QueuePageCopy(session, *page); }
    }

    winrt::fire_and_forget MainWindow::ContextMenuSavePageAsImage_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        try
        {
            if (m_isClosed || !m_pageSelectionController || !m_pageImageExporter) { co_return; }
            const auto session = m_pageSelectionController->ContextMenuSession();
            const auto page = m_pageSelectionController->ContextMenuPage();
            if (!session || !page) { co_return; }

            const winrt::hstring suggestedName{ urpdf::SuggestedPageImageFileName(session->m_fileName, *page) };
            auto file = co_await m_pageImageExporter->PickImageSaveFileAsync(suggestedName);
            if (!file || m_isClosed || !m_pageImageExporter) { co_return; }
            m_pageImageExporter->QueuePageSave(session, *page, std::move(file));
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: could not open save dialog for PDF page image.\n");
        }
    }

    void MainWindow::DocumentContextMenu_Opening(foundation::IInspectable const&, foundation::IInspectable const&)
    {
        const auto session = SelectedPdfDocument();
        ContextMenuFindInDocumentItem().IsEnabled(SearchButton().IsEnabled());
        ContextMenuZoomItem().IsEnabled(ZoomInButton().IsEnabled());
        ContextMenuRotateItem().IsEnabled(RotateButton().IsEnabled());
        ContextMenuBookViewItem().IsEnabled(BookViewButton().IsEnabled());
        ContextMenuBookViewItem().IsChecked(session && session->m_viewState.bookView);
        ContextMenuPrintItem().IsEnabled(PrintButton().IsEnabled());
    }

    void MainWindow::ToolbarOverflowMenu_Opening(foundation::IInspectable const&, foundation::IInspectable const&)
    {
        const auto session = SelectedPdfDocument();
        OverflowPreviousPageItem().IsEnabled(PreviousPageButton().IsEnabled());
        OverflowNextPageItem().IsEnabled(NextPageButton().IsEnabled());
        OverflowZoomInItem().IsEnabled(ZoomInButton().IsEnabled());
        OverflowZoomOutItem().IsEnabled(ZoomOutButton().IsEnabled());
        OverflowFitVerticallyItem().IsEnabled(FitPageSplitButton().IsEnabled());
        OverflowFitHorizontallyItem().IsEnabled(FitPageSplitButton().IsEnabled());
        OverflowRotateItem().IsEnabled(RotateButton().IsEnabled());
        OverflowBookViewItem().IsEnabled(BookViewButton().IsEnabled());
        OverflowBookViewItem().IsChecked(session && session->m_viewState.bookView);
        OverflowFullscreenItem().IsEnabled(FullscreenButton().IsEnabled());

        const auto overflowed = [](xaml::UIElement const& toolbarItem)
        {
            return toolbarItem.Visibility() == xaml::Visibility::Collapsed ? xaml::Visibility::Visible : xaml::Visibility::Collapsed;
        };
        OverflowPreviousPageItem().Visibility(overflowed(PreviousPageButton()));
        OverflowNextPageItem().Visibility(overflowed(NextPageButton()));
        OverflowNavigationSeparator().Visibility(
            OverflowPreviousPageItem().Visibility() == xaml::Visibility::Visible
            || OverflowNextPageItem().Visibility() == xaml::Visibility::Visible
                ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        OverflowZoomInItem().Visibility(overflowed(ZoomInButton()));
        OverflowZoomOutItem().Visibility(overflowed(ZoomOutButton()));
        OverflowRotateItem().Visibility(overflowed(RotateButton()));
        OverflowFitVerticallyItem().Visibility(overflowed(FitPageSplitButton()));
        OverflowFitHorizontallyItem().Visibility(overflowed(FitPageSplitButton()));
        OverflowFullscreenItem().Visibility(overflowed(FullscreenButton()));
        OverflowBookViewItem().Visibility(overflowed(BookViewButton()));
    }

    void MainWindow::ContextMenuPrint_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (PrintButton().IsEnabled()) { PrintButton_Click(nullptr, nullptr); }
    }

    void MainWindow::Print_Invoked(xaml::Input::KeyboardAccelerator const&, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (m_isClosed || !PrintButton().IsEnabled()
            || SettingsOverlay().Visibility() == xaml::Visibility::Visible
            || RootFrame().Content() != nullptr)
        {
            return;
        }
        args.Handled(true);
        PrintButton_Click(nullptr, nullptr);
    }

    void MainWindow::SelectAllPdfText_Invoked(xaml::Input::KeyboardAccelerator const&, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (m_pageSelectionController) { m_pageSelectionController->HandleSelectAllPdfTextAccelerator(args); }
    }

    void MainWindow::ContextMenuShowInFileExplorer_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        const auto session = m_pageSelectionController ? m_pageSelectionController->ContextMenuSession() : nullptr;
        if (!session || session->m_documentPath.empty()) { return; }
        try
        {
            const auto path = winrt::to_hstring(session->m_documentPath);
            if (PIDLIST_ABSOLUTE item = ILCreateFromPathW(path.c_str()))
            {
                const HRESULT result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
                ILFree(item);
                if (FAILED(result)) { OutputDebugStringW(L"urPDF: could not show the document in File Explorer.\n"); }
            }
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: could not show the document in File Explorer.\n");
        }
    }

    void MainWindow::ContextMenuCopyFilePath_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        const auto session = m_pageSelectionController ? m_pageSelectionController->ContextMenuSession() : nullptr;
        if (!session || session->m_documentPath.empty()) { return; }
        try
        {
            using namespace winrt::Windows::ApplicationModel::DataTransfer;
            DataPackage data;
            data.SetText(winrt::to_hstring(session->m_documentPath));
            Clipboard::SetContent(data);
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: could not copy the file path to the clipboard.\n");
        }
    }

    void MainWindow::ContextMenuFindInDocument_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentSearchController) { m_documentSearchController->OpenSearchBar(); }
    }

    void MainWindow::ContextMenuZoomIn_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleZoomInButtonClick(); }
    }

    void MainWindow::ContextMenuZoomOut_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleZoomOutButtonClick(); }
    }

    void MainWindow::ContextMenuResetZoom_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->ResetZoom(); }
    }

    void MainWindow::ContextMenuRotateClockwise_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->RotateClockwise(); }
    }

    void MainWindow::ContextMenuRotateCounterclockwise_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->RotateCounterclockwise(); }
    }

    void MainWindow::ContextMenuBookView_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleBookViewButtonClick(); }
    }

    winrt::fire_and_forget MainWindow::SaveImageAsMenuItem_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        try
        {
            if (m_isClosed || !m_pageImageExporter) { co_return; }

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
            if (m_pageRenderController) { m_pageRenderController->RequestTileRefresh(); }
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

    void MainWindow::NextPageButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleNextPageButtonClick(); }
    }

    void MainWindow::PreviousPageButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandlePreviousPageButtonClick(); }
    }

    void MainWindow::PdfScrollViewer_ViewChanged(foundation::IInspectable const& sender, controls::ScrollViewerViewChangedEventArgs const& args)
    {
        if (m_documentViewportController)
        {
            m_documentViewportController->HandleScrollViewerViewChanged(sender.as<controls::ScrollViewer>(), args);
            if (m_sidebar && !args.IsIntermediate()) { m_sidebar->FinishNavigation(); }
        }
    }

    // VIEW
    void MainWindow::RotateButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleRotateButtonClick(); }
    }

    void MainWindow::ZoomInButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleZoomInButtonClick(); }
    }

    void MainWindow::ZoomOutButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        if (m_documentViewportController) { m_documentViewportController->HandleZoomOutButtonClick(); }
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
    void MainWindow::PrintButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        auto strongThis = get_strong();
        if (m_isClosed || m_printController.IsActive() || PrintOverlay().Visibility() == xaml::Visibility::Visible) { return; }
        auto session = SelectedPdfDocument();
        if (!session || !session->m_layoutLoaded || session->m_pagecount <= 0) { return; }

        auto previousFocus = xaml::Input::FocusManager::GetFocusedElement(MainWindowUI().XamlRoot()).try_as<controls::Control>();
        PrintButton().IsEnabled(false);
        try
        {
            HWND hwnd = nullptr;
            const auto nativeWindow = this->try_as<::IWindowNative>();
            if (!nativeWindow) { throw winrt::hresult_no_interface(); }
            winrt::check_hresult(nativeWindow->get_WindowHandle(&hwnd));
            const auto visiblePage = m_documentViewportController
                ? m_documentViewportController->VisiblePageNumber(session) : std::nullopt;
            const int currentPage = std::clamp(visiblePage.value_or(session->m_currentPageIndex), 1, session->m_pagecount);
            urpdf::PrintJobInput input{ hwnd, std::wstring(session->m_fileName), session->m_documentPath,
                session->m_pagecount, currentPage };
            session.reset();

            const auto weakThis = get_weak();
            if (urpdf::AppSettings::Instance().Get().defaultPrintDialog == urpdf::PrintDialogMode::System)
            {
                RunPrintJob(std::move(input), std::nullopt);
                return;
            }
            m_printFocus = previousFocus;
            DocumentHost().IsEnabled(false);
            PrintOverlay().Visibility(xaml::Visibility::Visible);
            get_self<PrintDialogView>(PrintView())->Open(input, m_runtime,
                [weakThis, input](std::optional<urpdf::GdiPrintSettings> job)
                {
                    if (auto self = weakThis.get())
                    {
                        self->ClosePrintOverlay();
                        self->RunPrintJob(input, std::move(job));
                    }
                },
                [weakThis]
                {
                    if (auto self = weakThis.get())
                    {
                        self->CompletePrintJob(nullptr);
                        self->ClosePrintOverlay();
                    }
                });
        }
        catch (...)
        {
            ClosePrintOverlay();
            CompletePrintJob(std::current_exception());
        }
    }

    void MainWindow::ClosePrintOverlay()
    {
        if (PrintOverlay().Visibility() != xaml::Visibility::Visible) { return; }
        get_self<PrintDialogView>(PrintView())->Close();
        PrintOverlay().Visibility(xaml::Visibility::Collapsed);
        DocumentHost().IsEnabled(true);
        if (!m_printFocus || !m_printFocus.Focus(xaml::FocusState::Programmatic))
        {
            PdfScrollViewer().Focus(xaml::FocusState::Programmatic);
        }
        m_printFocus = nullptr;
    }

    void MainWindow::RunPrintJob(urpdf::PrintJobInput input, std::optional<urpdf::GdiPrintSettings> settings)
    {
        try
        {
            const auto weakThis = get_weak();
            if (m_printController.Start(std::move(input), m_runtime, DispatcherQueue(), m_workCancelled,
                [weakThis](int page, int total)
                {
                    if (auto self = weakThis.get(); self && !self->m_isClosed && !self->m_printController.IsCancelling())
                    {
                        self->PrintStatusText().Text(L"Printing page " + std::to_wstring(page)
                            + L" of " + std::to_wstring(total) + L"...");
                    }
                },
                [weakThis](std::exception_ptr error)
                {
                    if (auto self = weakThis.get()) { self->CompletePrintJob(error); }
                }, std::move(settings)))
            {
                PrintStatusText().Text(L"Preparing to print...");
                CancelPrintButton().IsEnabled(true);
                PrintStatus().Visibility(xaml::Visibility::Visible);
                return;
            }
        }
        catch (...)
        {
            CompletePrintJob(std::current_exception());
            return;
        }
        CompletePrintJob(nullptr);
    }

    void MainWindow::ShowAvailableUpdate(winrt::hstring const& tag)
    {
        UpdateBanner().Title(::urpdf::ReleaseTitle(tag));
        UpdateLink().NavigateUri(::urpdf::ReleaseUri(tag));
        UpdateBanner().IsOpen(true);
    }

    void MainWindow::CancelPrintButton_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&)
    {
        m_printController.Cancel();
        CancelPrintButton().IsEnabled(false);
        PrintStatusText().Text(L"Cancelling print...");
    }

    void MainWindow::CompletePrintJob(std::exception_ptr error)
    {
        m_printController.Finish();
        if (m_isClosed) { return; }
        PrintStatus().Visibility(xaml::Visibility::Collapsed);
        const auto session = SelectedPdfDocument();
        PrintButton().IsEnabled(session && session->m_layoutLoaded && session->m_pagecount > 0);
        if (!error) { return; }
        try
        {
            std::rethrow_exception(error);
        }
        catch (...)
        {
            ShowDocumentErrorAsync(CurrentDocumentErrorMessage(L"The document could not be printed."), L"Couldn't print document");
        }
    }
}
