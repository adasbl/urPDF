#pragma once

// Generated
#include "MainWindow.g.h"

// Project
#include "Pdf/MuPdfRuntime.h"
#include "Printing/PrintController.h"
#include "Rendering/PdfDocumentSession.h"
#include "Settings/AppSettings.h"
#include "Settings/SettingsBackdropGesture.h"
#include "Startup/WindowCreationOptions.h"

// Standard C++
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Data.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>

namespace winrt::urPDF::implementation
{
    namespace xaml       = winrt::Microsoft::UI::Xaml;
    namespace controls   = winrt::Microsoft::UI::Xaml::Controls;
    namespace foundation = winrt::Windows::Foundation;

    struct PendingDocumentOpen;
    class DefaultViewerPromptController;
    class DocumentOpenController;
    class DocumentSearchController;
    class DocumentSidebarController;
    class DocumentViewportController;
    class PageImageExporter;
    class PageOverlayController;
    class PageRenderController;
    class PageSelectionController;
    class TabController;
    class WindowFullscreenController;

    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();
        explicit MainWindow(urpdf::WindowCreationOptions const& options);
        ~MainWindow();

        int32_t DisplayPageNumber();
        void DisplayPageNumber(int32_t value);
        int32_t DisplayPageCount();
        void DisplayPageCount(int32_t value);

        void ApplyTheme(winrt::hstring const& themeName);
        void ApplyBackdrop(urpdf::Backdrop backdrop);
        void RefreshBackdrop();
        void ApplySelectionColor(bool useWindowsAccentColor);
        void LoadSettings();

        // Selection commands for the selected PDF tab, called on the UI thread.
        void SelectAll();
        bool HasSelection();
        bool HasImageSelection();
        bool CopySelectionText(); // Returns whether a clipboard request was queued.
        bool CopySelectedImage(); // Returns whether an image clipboard request was queued.

        winrt::fire_and_forget OpenPdfFileAsync(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        winrt::fire_and_forget OpenPdfInNewWindowAsync(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void OpenDocument(urpdf::WindowCreationOptions const& document, std::optional<winrt::weak_ref<controls::TabViewItem>> targetTab = std::nullopt);
        void BringToFront();
        void PrepareForDeferredPresentation();
        void ShowPreparedWindow();
        void UpdateTitleBarPassthroughRegions();
        bool CanDetachTab(controls::TabViewItem const& tab);
        void CloseIfEmpty();
        std::shared_ptr<PdfDocumentSession> DetachTab(controls::TabViewItem const& tab);
        bool DetachEmptyTab(controls::TabViewItem const& tab);
        controls::TabViewItem AttachTab(std::shared_ptr<PdfDocumentSession> const& session, int32_t index, controls::TabViewItem const& transferredTab = nullptr);
        controls::TabViewItem AttachEmptyTab(controls::TabViewItem const& tab, int32_t index);
        void TabView_TabDragStarting(controls::TabView const& sender, controls::TabViewTabDragStartingEventArgs const& args);
        void TabView_TabDragCompleted(controls::TabView const& sender, controls::TabViewTabDragCompletedEventArgs const& args);
        void TabView_TabStripDragOver(foundation::IInspectable const& sender, xaml::DragEventArgs const& args);
        void TabView_TabStripDrop(foundation::IInspectable const& sender, xaml::DragEventArgs const& args);
        void TabView_TabDroppedOutside(controls::TabView const& sender, controls::TabViewTabDroppedOutsideEventArgs const& args);
        void TabView_AddButtonClick(foundation::IInspectable const& sender, foundation::IInspectable const& args);
        void TabView_TabCloseRequested(foundation::IInspectable const& sender, controls::TabViewTabCloseRequestedEventArgs const& args);
        void TabView_Loaded(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void TabView_SelectionChanged(foundation::IInspectable const& sender, controls::SelectionChangedEventArgs const& args);
        void EmptyTab_DragOver(foundation::IInspectable const& sender, xaml::DragEventArgs const& args);
        void EmptyTab_DragLeave(foundation::IInspectable const& sender, xaml::DragEventArgs const& args);
        winrt::fire_and_forget EmptyTab_Drop(foundation::IInspectable const& sender, xaml::DragEventArgs const& args);
        void RenderVisiblePagesAsync();
        void PdfScrollViewer_ViewChanged(foundation::IInspectable const& sender, controls::ScrollViewerViewChangedEventArgs const& args);
        void CopyPdfText_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void ClearPdfSelection_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void ToggleFullscreen_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void FindInDocument_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void FindNext_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void FindPrevious_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void SearchButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void SearchTextBox_TextChanged(foundation::IInspectable const& sender, controls::TextChangedEventArgs const& args);
        void SearchTextBox_KeyDown(foundation::IInspectable const& sender, xaml::Input::KeyRoutedEventArgs const& args);
        void SearchPreviousButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void SearchNextButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void SearchCloseButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void PdfScrollViewer_Tapped(foundation::IInspectable const& sender, xaml::Input::TappedRoutedEventArgs const& args);
        void PdfScrollViewer_ContextRequested(xaml::UIElement const& sender, xaml::Input::ContextRequestedEventArgs const& args);
        void CopyImageMenuItem_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        winrt::fire_and_forget SaveImageAsMenuItem_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuCopy_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuFindSelection_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuSelectAll_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuOpenLink_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuCopyLinkAddress_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuGoToPage_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuCopyPageText_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuCopyPageAsImage_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        winrt::fire_and_forget ContextMenuSavePageAsImage_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void DocumentContextMenu_Opening(foundation::IInspectable const& sender, foundation::IInspectable const& args);
        void ToolbarOverflowMenu_Opening(foundation::IInspectable const& sender, foundation::IInspectable const& args);
        void ContextMenuFindInDocument_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuZoomIn_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuZoomOut_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuResetZoom_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuRotateClockwise_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuRotateCounterclockwise_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuBookView_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuPrint_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void Print_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void SelectAllPdfText_Invoked(xaml::Input::KeyboardAccelerator const& sender, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void ContextMenuShowInFileExplorer_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ContextMenuCopyFilePath_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void PagesRepeater_ElementPrepared(foundation::IInspectable const& sender, controls::ItemsRepeaterElementPreparedEventArgs const& args);
        void PagesRepeater_ElementClearing(foundation::IInspectable const& sender, controls::ItemsRepeaterElementClearingEventArgs const& args);
        void TextSelectionLayer_PointerEntered(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void TextSelectionLayer_PointerPressed(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void TextSelectionLayer_PointerMoved(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void PageText_PointerMoved(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void PageText_PointerReleased(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void PageText_PointerCanceled(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void PageText_DoubleTapped(foundation::IInspectable const& sender, xaml::Input::DoubleTappedRoutedEventArgs const& args);
        void SettingsButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void SettingsOverlay_KeyDown(foundation::IInspectable const& sender, xaml::Input::KeyRoutedEventArgs const& args);
        void SettingsOverlay_PointerPressed(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void SettingsOverlay_PointerReleased(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void SettingsOverlay_PointerCanceled(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void RotateButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void PageNumberBox_ValueChanged(controls::NumberBox const& sender, controls::NumberBoxValueChangedEventArgs const& args);
        void NextPageButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void PreviousPageButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void BookViewButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void AboutButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void ExitMenuItem_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void PrintButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void ShowAvailableUpdate(winrt::hstring const& tag);
        void CancelPrintButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void DefaultPdfViewerPromptDismiss_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        winrt::fire_and_forget DefaultPdfViewerPromptOpenSettings_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void ZoomInButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void ZoomOutButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void FitPageSplitButton_Click(controls::SplitButton const& sender, controls::SplitButtonClickEventArgs const& args);
        void FitVerticallyMenuItem_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void FitHorizontallyMenuItem_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        void FullscreenButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void FullscreenExitButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void FullscreenExitButton_PointerEntered(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);
        void FullscreenExitButton_PointerExited(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args);

        winrt::event_token PropertyChanged(xaml::Data::PropertyChangedEventHandler const& handler);
        void PropertyChanged(winrt::event_token const& token) noexcept;

    private:
        winrt::fire_and_forget ShowDocumentErrorAsync(winrt::hstring message, winrt::hstring title = L"Couldn't open document");
        winrt::fire_and_forget CompleteDeferredPresentation();

        bool TransferTabFrom(MainWindow& source, controls::TabViewItem const& tab, int32_t index);
        void ShutdownMuPdfWork() noexcept;
        void ApplyMinimumWindowSize();
        bool OwnsDocument(std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t documentId) const noexcept;
        void SyncSearchBarToDocument(std::shared_ptr<PdfDocumentSession> const& session);
        void UpdateDocumentToolbar(std::shared_ptr<PdfDocumentSession> const& session);
        void CompletePrintJob(std::exception_ptr error);
        std::shared_ptr<PdfDocumentSession> SelectedPdfDocument();
        void ScheduleAboutPageWarmup();
        void WarmUpAboutPage();

        std::shared_ptr<urpdf::MuPdfRuntime> m_runtime;
        std::shared_ptr<std::atomic<bool>> m_workCancelled{ std::make_shared<std::atomic<bool>>(false) };
        int32_t m_pageNumber{ 0 };
        int32_t m_pageCounter{ 0 };
        winrt::event<xaml::Data::PropertyChangedEventHandler> m_propertyChanged;

        void CloseSettingsOverlay();
        bool IsOnSettingsBackdrop(xaml::Input::PointerRoutedEventArgs const& args);
        urpdf::SettingsBackdropGesture m_settingsBackdrop;
        controls::Control m_settingsFocus{ nullptr };

        void RunPrintJob(urpdf::PrintJobInput input, std::optional<urpdf::GdiPrintSettings> settings);
        void ClosePrintOverlay();
        controls::Control m_printFocus{ nullptr };
        PrintController m_printController;
        std::unique_ptr<WindowFullscreenController> m_windowFullscreenController;
        std::unique_ptr<DefaultViewerPromptController> m_defaultViewerPromptController;
        std::unique_ptr<PageOverlayController> m_pageOverlayController;
        std::unique_ptr<PageRenderController> m_pageRenderController;
        std::unique_ptr<DocumentSearchController> m_documentSearchController;
        std::unique_ptr<PageImageExporter> m_pageImageExporter;
        std::unique_ptr<PageSelectionController> m_pageSelectionController;
        std::unique_ptr<DocumentSidebarController> m_sidebar;
        std::unique_ptr<DocumentViewportController> m_documentViewportController;
        std::unique_ptr<DocumentOpenController> m_documentOpenController;
        std::unique_ptr<TabController> m_tabController;
        winrt::urPDF::AboutPage::BackRequested_revoker m_aboutBackRequestedRevoker;
        bool m_aboutPageWarmupQueued{ false };
        bool m_aboutPageWarmedUp{ false };
        bool m_isClosed{ false };
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}
