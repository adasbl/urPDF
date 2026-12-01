#pragma once

// Generated
#include "MainWindow.g.h"

// Project
#include "Core/DocumentViewState.h"
#include "Core/PageBitmapCacheKey.h"
#include "Core/PageCoordinateMapping.h"
#include "Core/PageLinks.h"
#include "Core/PageOverlayState.h"
#include "Core/PageSearch.h"
#include "Core/PageText.h"
#include "Pdf/MuPdfRuntime.h"
#include "PdfPageLayout.h"
#include "Settings/AppSettings.h"
#include "Settings/WindowPlacement.h"
#include "Startup/WindowCreationOptions.h"

// External libraries
extern "C" {
#include <mupdf/fitz.h>
}

// Standard C++
#include <atomic>
#include <chrono>
#include <map>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Graphics.Printing.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Data.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Printing.h>

namespace winrt::urPDF::implementation
{
    namespace xaml        = winrt::Microsoft::UI::Xaml;
    namespace controls    = winrt::Microsoft::UI::Xaml::Controls;
    namespace imaging     = winrt::Microsoft::UI::Xaml::Media::Imaging;
    namespace dispatching = winrt::Microsoft::UI::Dispatching;
    namespace foundation  = winrt::Windows::Foundation;
    namespace storage     = winrt::Windows::Storage;

    enum class PageRenderState
    {
        ready,
        unloaded,
        loading,
        error
    };


    enum class PageRenderOutcome
    {
        applied,
        discarded,
        error
    };


    struct PageRenderMetrics
    {
        double elapsedMs{ 0.0 };
        std::uint64_t generation{ 0 };
        double zoom{ 1.0 };
        double renderScale{ 0.0 };
        int renderScaleBucket{ 0 };
        int rotation{ 0 };
        bool bitmapCreated{ false };
        int32_t pixelWidth{ 0 };
        int32_t pixelHeight{ 0 };
        std::uint64_t pixelCount{ 0 };
        std::uint64_t estimatedBufferBytes{ 0 };
        std::uint64_t documentId{ 0 };
        int32_t pageNumber{ 0 };
        PageRenderOutcome status{ PageRenderOutcome::discarded };
    };


    // A bitmap and the exact raster geometry that produced it travel together.
    struct PageBitmap
    {
        imaging::WriteableBitmap source{ nullptr };
        urpdf::PageRasterGeometry geometry;
    };

    struct SoftwarePageBitmap
    {
        winrt::Windows::Graphics::Imaging::SoftwareBitmap source{ nullptr };
        urpdf::PageRasterGeometry geometry;
    };

    struct PageSlot
    {
        fz_rect pdfBounds{};
        PageRenderState state{ PageRenderState::unloaded };
        std::optional<PageBitmap> bitmap;
        std::uint64_t generation{ 0 };
        int renderScaleBucket{ 0 };

        std::optional<PageRenderMetrics> lastRenderMetrics;

        bool requestInFlight{ false };
        std::uint64_t requestGeneration{ 0 };
        int requestRenderScaleBucket{ 0 };
        int requestRotation{ 0 };

        bool IsRequestInFlight(std::uint64_t generationValue, int scaleBucket, int rotation) const noexcept
        {
            return requestInFlight && requestGeneration == generationValue && requestRenderScaleBucket == scaleBucket && requestRotation == rotation;
        }
    };


    enum class PageRenderPriority
    {
        visible = 0,
        prefetch = 1
    };


    struct PageRenderRequest
    {
        int32_t pageIndex{ 0 };
        PageRenderPriority priority{ PageRenderPriority::visible };
        int32_t distance{ 0 };
    };


    struct PageViewRange
    {
        int32_t firstVisible{ 0 };
        int32_t lastVisible{ -1 };
        int32_t keepFirst{ 0 };
        int32_t keepLast{ -1 };
    };


    struct PageBitmapCacheViewContext
    {
        std::uint64_t documentId{ 0 };
        int32_t firstPage{ 0 };
        int32_t lastPage{ -1 };
        int rotation{ 0 };
        std::vector<int> renderScaleBuckets;
    };


    using urpdf::PageBitmapCacheKey;
    using urpdf::PageBitmapCacheKeyHash;


    struct PageBitmapCacheMetrics
    {
        std::uint64_t hits{ 0 };
        std::uint64_t misses{ 0 };

        std::optional<double> HitRate() const noexcept
        {
            if (hits == 0 && misses == 0)
            {
                return std::nullopt;
            }

            return static_cast<double>(hits) / (static_cast<double>(hits) + static_cast<double>(misses));
        }
    };


    class PageBitmapCache
    {
        struct CacheEntry
        {
            PageBitmap bitmap;
            std::size_t memoryBytes{ 0 };
            std::list<PageBitmapCacheKey>::iterator lruPosition;
        };

        void MarkAsRecentlyUsed(std::unordered_map<PageBitmapCacheKey, CacheEntry, PageBitmapCacheKeyHash>::iterator cacheEntry);
        bool TryEvictOneEntry();
        void EvictEntry(PageBitmapCacheKey const& key);

        std::size_t m_budgetBytes{ 0 };
        std::size_t m_usedBytes{ 0 };
        PageBitmapCacheMetrics m_metrics;
        bool m_hasViewContext{ false };
        PageBitmapCacheViewContext m_viewContext;
        std::list<PageBitmapCacheKey> m_lru;
        std::unordered_map<PageBitmapCacheKey, CacheEntry, PageBitmapCacheKeyHash> m_entries;

    public:
        explicit PageBitmapCache(std::size_t budgetBytes);

        std::optional<PageBitmap> TryGetBitmap(PageBitmapCacheKey const& key);
        void StoreBitmap(PageBitmapCacheKey const& key, PageBitmap const& bitmap);
        void ClearDocumentEntries(std::uint64_t documentId);

        PageBitmapCacheMetrics GetMetrics() const noexcept { return m_metrics; }

        void SetViewContext(PageBitmapCacheViewContext const& context);
        void TrimToBudget();
    };


    struct DocumentRenderMetrics
    {
        std::optional<std::chrono::steady_clock::time_point> openStartedAt;
        std::optional<double> firstPageAttachedMs;
        std::optional<int32_t> firstVisiblePageIndex;
        std::optional<PageRenderMetrics> lastRenderAttempt;
        double totalRenderMs{ 0.0 };
        std::uint64_t appliedRenderCount{ 0 };
        std::uint64_t discardedRenderCount{ 0 };
        std::uint64_t failedRenderCount{ 0 };
    };


    class PdfTabInfo
    {
    public:
        PdfTabInfo(std::shared_ptr<urpdf::MuPdfRuntime> runtime, std::string documentPath);
        ~PdfTabInfo();

        void OpenDocument();

        winrt::hstring m_openedFilePath;
        winrt::hstring m_fileName = L"unknown";
        std::vector<PageSlot> m_renderedPages;
        std::vector<urpdf::PageLinksSlot> m_pageLinks;
        std::vector<urpdf::PageTextSlot> m_pageText;
        std::optional<urpdf::TextSelection> m_textSelection;
        std::optional<urpdf::PendingTextPosition> m_pendingTextAnchor;
        std::optional<urpdf::PendingTextPosition> m_pendingTextFocus;
        std::optional<urpdf::WordSelectionPoints> m_wordSelectionPoints;
        std::optional<urpdf::PageImageSelection> m_selectedImage;
        std::optional<urpdf::PendingTextPosition> m_pendingImageClick;
        urpdf::DocumentSearchState m_search;
        std::shared_ptr<std::atomic<bool>> m_searchCancelled;
        bool m_searchBarOpen{ false };
        std::wstring m_searchDraftQuery;
        int32_t m_currentPageIndex = { 1 };
        urpdf::DocumentViewState m_viewState{};
        bool m_hasViewAnchor{ false };
        double m_renderZoom{ 1.0 };
        std::atomic<std::uint64_t> m_renderGeneration{ 0 };
        
        std::shared_ptr<urpdf::MuPdfRuntime> m_runtime;
        urpdf::MuPdfRuntime::Context m_ctx;
        std::mutex m_documentMutex;
        std::string m_documentPath;
        fz_document* m_doc{ nullptr };
        int m_pagecount{ 0 };
        bool m_layoutLoaded{ false };
        std::vector<fz_rect> m_pageBounds;
        std::uint64_t m_documentId{ 0 };
        std::uint64_t m_slotBitmapReuses{ 0 };
        DocumentRenderMetrics m_renderMetrics;

        int32_t m_retainedPageFirst{ 0 };
        int32_t m_retainedPageLast{ -1 };
    };


    struct PageOverlayElement
    {
        urpdf::PageOverlayState state;
        std::weak_ptr<PdfTabInfo> document;
        std::optional<PageBitmap> bitmap;
        xaml::FrameworkElement::SizeChanged_revoker sizeChangedRevoker;
        bool linkAreasBuilt{ false };
        bool imageAreasBuilt{ false };
        bool searchHighlightsBuilt{ false };
        bool selectionBuilt{ false };
    };

    struct PageTextClick
    {
        std::weak_ptr<PdfTabInfo> document;
        foundation::Point position;
        std::uint64_t timestamp;
        int32_t page;
    };

    struct PageTextDrag
    {
        xaml::UIElement capture;
        xaml::UIElement manipulationLayer;
        xaml::Input::Pointer pointer;
        PageTextClick press;
        foundation::Point position;
        bool byWord{ false };
        bool moved{ false };
    };

    struct PendingSelectionCopy
    {
        std::weak_ptr<PdfTabInfo> document;
        int32_t nextPage{ 0 };
        DWORD clipboardSequence{ 0 };
    };

    struct ContextMenuImageTarget
    {
        std::weak_ptr<PdfTabInfo> document;
        urpdf::PageImageSelection selection;
    };

    struct PageSearchBatch
    {
        int32_t pageIndex{ 0 };
        std::vector<urpdf::SearchMatch> matches;
    };

    struct PendingDocumentOpen
    {
        urpdf::WindowCreationOptions document;
        std::optional<winrt::weak_ref<controls::TabViewItem>> targetTab;
    };

    struct PendingPageFit
    {
        int pageNumber{ 1 };
        bool bookView{ false };
    };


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
        void ApplyBackdrop(winrt::hstring const& transparency);
        void ApplyTextSelectionColor(bool useWindowsAccentColor);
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
        std::shared_ptr<PdfTabInfo> DetachTab(controls::TabViewItem const& tab);
        bool DetachEmptyTab(controls::TabViewItem const& tab);
        controls::TabViewItem AttachTab(std::shared_ptr<PdfTabInfo> const& pdfTab, int32_t index, controls::TabViewItem const& transferredTab = nullptr);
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
        winrt::fire_and_forget PdfScrollViewer_ViewChanged(foundation::IInspectable const& sender, controls::ScrollViewerViewChangedEventArgs const& args);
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
        winrt::fire_and_forget RotateButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void PageNumberBox_ValueChanged(controls::NumberBox const& sender, controls::NumberBoxValueChangedEventArgs const& args);
        void NextPageButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void PreviousPageButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void BookViewButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void AboutButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        winrt::fire_and_forget PrintButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        void CloseSettings_Click(foundation::IInspectable const&, xaml::RoutedEventArgs const&);
        void DefaultPdfViewerPromptDismiss_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        winrt::fire_and_forget DefaultPdfViewerPromptOpenSettings_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& args);
        winrt::fire_and_forget ZoomInButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
        winrt::fire_and_forget ZoomOutButton_Click(foundation::IInspectable const& sender, xaml::RoutedEventArgs const& e);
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
        foundation::IAsyncOperation<storage::StorageFile> PickPdfFileAsync();
        void OpenPdfFileAsync(PendingDocumentOpen request);
        winrt::fire_and_forget OpenPdfPathAsync(PendingDocumentOpen request);
        winrt::fire_and_forget ShowOpenErrorAsync(winrt::hstring message);
        void ScheduleDefaultPdfViewerPrompt();
        void MaybeShowDefaultPdfViewerPrompt();
        void DismissDefaultPdfViewerPrompt();
        void RefreshDefaultPdfViewerUi();
        controls::ContentDialog m_openErrorDialog{ nullptr };
        std::list<winrt::hstring> m_openErrorMessages;

        std::shared_ptr<urpdf::MuPdfRuntime> m_runtime;
        std::map<controls::TabViewItem, std::shared_ptr<PdfTabInfo>> m_openedTabs;
        std::shared_ptr<PdfTabInfo> m_loadingTab;
        std::optional<winrt::weak_ref<controls::TabViewItem>> m_loadingTargetTab;
        std::shared_ptr<std::atomic<bool>> m_workCancelled{ std::make_shared<std::atomic<bool>>(false) };
        std::weak_ptr<PdfTabInfo> m_presentedTab;
        int32_t m_pageNumber{ 0 };
        int32_t m_pageCounter{ 0 };
        std::deque<PendingDocumentOpen> m_pendingOpens;
        bool m_isTabViewLoaded{ false };
        bool m_isResolvingPendingOpen{ false };
        bool m_pendingOpensQueued{ false };
        bool m_createInitialEmptyTab{ true };
        winrt::event<xaml::Data::PropertyChangedEventHandler> m_propertyChanged;

        xaml::Printing::PrintDocument m_printDocument{ nullptr };
        winrt::Windows::Graphics::Printing::PrintManager m_printManager{ nullptr };
        winrt::event_token m_printTaskRequestedToken{};
        bool m_isRendering{ false };
        urpdf::ViewStateGuard m_viewStateGuard;
        bool m_isViewChanging{ false };
        std::weak_ptr<PdfTabInfo> m_pendingLayoutViewSaveTab;
        std::optional<double> m_pendingLayoutViewOffsetX;
        std::optional<double> m_pendingLayoutViewOffsetY;
        std::optional<double> m_pendingLayoutViewZoom;
        std::optional<std::array<double, 10>> m_pendingViewSnapshot;
        enum class ViewRestorePhase { None, Layout, Zoom, Offsets };
        ViewRestorePhase m_viewRestorePhase{ ViewRestorePhase::None };
        std::optional<urpdf::DocumentViewState> m_pendingRestoreState;
        bool m_pendingRestoreHasAnchor{ false };
        std::optional<PendingPageFit> m_pendingPageFit;
        urpdf::PageFitMode m_lastPageFitMode{ urpdf::PageFitMode::Vertical };
        bool m_viewOperationReady{ false };
        bool m_layoutViewSaveQueued{ false };
        xaml::Media::CompositionTarget::Rendering_revoker m_viewStateRenderingRevoker;
        bool m_zoomWasEnabled{ false };
        bool m_isVisibleRenderRunning{ false };
        bool m_isPageLinksLoadRunning{ false };
        bool m_isPageTextLoadRunning{ false };
        std::deque<std::pair<std::weak_ptr<PdfTabInfo>, int32_t>> m_pageTextLoadQueue;
        bool m_isClosed{ false };
        urpdf::WindowState m_windowState;
        urpdf::FullscreenWindowTracker m_fullscreenTracker;
        std::optional<WINDOWPLACEMENT> m_preFullscreenPlacement;
        dispatching::DispatcherQueueTimer m_fullscreenExitHideTimer{ nullptr };
        xaml::Input::PointerEventHandler m_documentViewPointerMovedHandler{ nullptr };
        xaml::Media::CompositionTarget::Rendered_revoker m_fullscreenTransitionRenderedRevoker;
        bool m_dwmTransitionsDisabled{ false };
        bool m_isPointerOverFullscreenExitButton{ false };
        winrt::Microsoft::UI::Windowing::AppWindow m_observedAppWindow{ nullptr };
        winrt::event_token m_windowChangedToken{};
        winrt::event_token m_windowClosingToken{};
        bool m_presentationPending{ false };
        xaml::Media::CompositionTarget::Rendered_revoker m_firstFrameRenderedRevoker;
        std::optional<winrt::Microsoft::UI::WindowId> m_sourceWindowToClose;
        winrt::Windows::Graphics::PointInt32 m_tabDragOffset{};
        winrt::Microsoft::UI::Input::InputNonClientPointerSource m_moveSizeInput{ nullptr };
        winrt::event_token m_enteredMoveSizeToken{};
        winrt::event_token m_exitedMoveSizeToken{};
        std::optional<std::vector<winrt::Windows::Graphics::RectInt32>> m_passthroughRects;
        xaml::XamlRoot m_observedXamlRoot{ nullptr };
        xaml::XamlRoot::Changed_revoker m_xamlRootChangedRevoker;
        dispatching::DispatcherQueueTimer m_dpiRenderTimer{ nullptr };
        double m_lastRasterizationScale{ 1.0 };
        bool m_dpiRefreshPending{ false };
        dispatching::DispatcherQueueTimer m_zoomRenderTimer{ nullptr };
        std::weak_ptr<PdfTabInfo> m_pendingZoomTab;
        bool m_zoomIsIntermediate{ false };
        bool m_zoomDebounceElapsed{ false };
        int m_layoutRotation{ 0 };
        PageBitmapCache m_pageBitmapCache{ 256ull * 1024ull * 1024ull };
        foundation::Collections::IObservableVector<foundation::IInspectable> m_pageRepeaterItems{ nullptr };
        std::map<xaml::UIElement, std::shared_ptr<PageOverlayElement>> m_pageOverlays;
        bool m_allowSelectingImages{ true };
        bool m_useWindowsAccentColorForTextSelection{ true };
        std::optional<PageTextDrag> m_pageTextDrag;
        std::optional<PageTextClick> m_lastPageTextClick;
        dispatching::DispatcherQueueTimer m_pageTextScrollTimer{ nullptr };
        std::optional<PendingSelectionCopy> m_pendingSelectionCopy;
        std::optional<ContextMenuImageTarget> m_contextMenuImage;
        dispatching::DispatcherQueueTimer m_searchDebounceTimer{ nullptr };
        std::weak_ptr<PdfTabInfo> m_pendingSearchTab;
        std::wstring m_pendingSearchQuery;
        bool m_isSyncingSearchText{ false };

        void CloseTab(controls::TabViewItem const& tab);
        winrt::fire_and_forget CompleteDeferredPresentation();
        void CloseTransferredSourceWindow();
        bool CanTransferTab(controls::TabViewItem const& tab, bool allowViewRestore);
        bool CanReceiveTabFrom(MainWindow& source, controls::TabViewItem const& tab);
        bool TransferTabFrom(MainWindow& source, controls::TabViewItem const& tab, int32_t index);
        std::shared_ptr<PdfTabInfo> DetachTabForTransfer(controls::TabViewItem const& tab, bool allowViewRestore);
        void ShutdownMuPdfWork() noexcept;
        void CompleteDocumentOpen(std::shared_ptr<PdfTabInfo> const& pdfTab, std::uint64_t generation, int pagecount, std::vector<fz_rect> pageBounds, std::exception_ptr error);
        void CompletePageRender(std::weak_ptr<PdfTabInfo> const& weakTab, PageRenderMetrics metrics, std::optional<SoftwarePageBitmap> const& bitmap, bool rendered, std::exception_ptr error, bool scheduleNext = true);
        void ReadViewGeometry(std::shared_ptr<PdfTabInfo> const& pdfTab, std::vector<urpdf::PageRect>& pages, urpdf::ViewportGeometry& viewport);
        std::optional<int32_t> VisiblePageNumber(std::shared_ptr<PdfTabInfo> const& pdfTab);
        std::optional<urpdf::DocumentViewState> CaptureViewState(std::shared_ptr<PdfTabInfo> const& pdfTab);
        void SaveViewState(std::shared_ptr<PdfTabInfo> const& pdfTab);
        bool HasViewGeometry(std::shared_ptr<PdfTabInfo> const& pdfTab);
        void UpdatePageCounter(std::shared_ptr<PdfTabInfo> const& pdfTab);
        void RestoreViewState(std::shared_ptr<PdfTabInfo> const& pdfTab);
        urpdf::ViewStateGuard::Operation DeferViewStateSave(std::shared_ptr<PdfTabInfo> const& pdfTab);
        bool IsCurrentViewOperation(std::shared_ptr<PdfTabInfo> const& pdfTab, urpdf::ViewStateGuard::Operation operation);
        void FinishViewStateChange(std::shared_ptr<PdfTabInfo> const& pdfTab, urpdf::ViewStateGuard::Operation operation);
        void CancelPendingViewStateSave();
        void QueuePendingViewStateSave();
        void AdvanceViewStateChange(std::shared_ptr<PdfTabInfo> const& pdfTab, urpdf::ViewStateGuard::Operation operation);
        void ScrollToPage(int32_t page);
        void UpdateFitPageSplitButtonPresentation();
        void SyncFitPageSplitButtonVisuals();
        void ApplyPageFit(urpdf::PageFitMode mode);
        bool TryAcquireRenderingLock();
        void RestoreWindowState();
        void TrackWindowState();
        void StopTrackingWindowState() noexcept;
        void CaptureWindowState();
        void SaveWindowState();
        bool IsAppWindowFullscreen();
        bool IsFullscreen();
        bool CanEnterFullscreen();
        void EnterFullscreen();
        void ExitFullscreen();
        void ToggleFullscreen();
        void SetDwmTransitionsDisabled(bool disabled) noexcept;
        void SuppressDwmTransitionsForFullscreenTransition();
        void HandleAppWindowPresenterChanged();
        void ApplyFullscreenChrome(bool fullscreen);
        void ShowFullscreenExitButton();
        void ScheduleFullscreenExitButtonHide();
        void HideFullscreenExitButton();
        void HandleDocumentViewPointerMoved(foundation::Point position);
        void ReleaseRenderingLock();
        void ProcessPendingOpens();
        void SchedulePendingOpens();
        void UpdateRenderZoom(std::shared_ptr<PdfTabInfo> const& pdfTab, double zoom, bool isIntermediate);
        void ApplyPendingRenderZoom();
        void CancelPendingZoomRender();
        void AttachDpiObserver();
        void DetachDpiObserver();
        void RequestDpiRefresh();
        void ApplyPendingDpiRefresh();
        void RebuildPagesContainer(std::shared_ptr<PdfTabInfo> const& pdfTab, std::vector<PageSlot> const& pages, urpdf::ViewStateGuard::Operation operation);
        void ConfigurePageElement(xaml::UIElement const& element, std::size_t pageIndex);
        void EnsurePageLinks(std::shared_ptr<PdfTabInfo> const& document, int32_t pageIndex);
        void CompletePageLinksLoad(std::weak_ptr<PdfTabInfo> const& weakTab, std::uint64_t documentId,
            int32_t pageIndex, std::uint64_t requestId, std::vector<urpdf::PageLink> links, bool loaded, std::exception_ptr error);
        void BuildPageLinkAreas(xaml::UIElement const& element, PageOverlayElement& entry,
            std::shared_ptr<PdfTabInfo> const& document, urpdf::PageOverlayState::Binding binding);
        void EnsurePageText(std::shared_ptr<PdfTabInfo> const& document, int32_t pageIndex, bool prioritize = false);
        void StartNextPageTextLoad();
        void CompletePageTextLoad(std::weak_ptr<PdfTabInfo> const& weakTab, std::uint64_t documentId,
            int32_t pageIndex, std::uint64_t requestId, urpdf::PageText text, bool loaded, std::exception_ptr error);
        bool OwnsDocument(std::shared_ptr<PdfTabInfo> const& document, std::uint64_t documentId) const noexcept;
        void CancelPendingSearchDebounce(std::shared_ptr<PdfTabInfo> const& document = nullptr) noexcept;
        void CancelActiveSearchSession(std::shared_ptr<PdfTabInfo> const& document) noexcept;
        void ScheduleDocumentSearch(std::shared_ptr<PdfTabInfo> const& document, std::wstring query);
        void ExecutePendingDebouncedSearch();
        void TriggerImmediateDocumentSearch(std::shared_ptr<PdfTabInfo> const& document, std::wstring_view query);
        void StartDocumentSearch(std::shared_ptr<PdfTabInfo> const& document, std::wstring_view query);
        void ClearDocumentSearch(std::shared_ptr<PdfTabInfo> const& document);
        void CloseDocumentSearch(std::shared_ptr<PdfTabInfo> const& document);
        void ResetPendingDocumentSearch(std::shared_ptr<PdfTabInfo> const& document) noexcept;
        void ApplyDocumentSearchBatch(std::weak_ptr<PdfTabInfo> const& weakTab, std::uint64_t documentId,
            std::uint64_t requestId, std::vector<PageSearchBatch> batches);
        void CompleteDocumentSearch(std::weak_ptr<PdfTabInfo> const& weakTab, std::uint64_t documentId,
            std::uint64_t requestId, bool completed, std::exception_ptr error);
        int32_t CurrentSearchPageIndex(std::shared_ptr<PdfTabInfo> const& document);
        void ScrollToSearchMatch(std::shared_ptr<PdfTabInfo> const& document, urpdf::SearchMatch const& match);
        void NavigateToNextSearchMatch(std::shared_ptr<PdfTabInfo> const& document);
        void NavigateToPreviousSearchMatch(std::shared_ptr<PdfTabInfo> const& document);
        void RefreshPageSearchHighlights(std::shared_ptr<PdfTabInfo> const& document, int32_t pageIndex);
        void RefreshAllSearchHighlights(std::shared_ptr<PdfTabInfo> const& document);
        void UpdateSearchBarStatus(std::shared_ptr<PdfTabInfo> const& document);
        bool CanUseDocumentSearch();
        bool IsFocusInsideElement(xaml::DependencyObject const& container);
        void OpenSearchBar();
        void CloseSearchBar();
        void SyncSearchBarToDocument(std::shared_ptr<PdfTabInfo> const& document);
        void ResolvePendingTextPositions(std::shared_ptr<PdfTabInfo> const& document, int32_t pageIndex);
        void UpdateWordTextSelection(std::shared_ptr<PdfTabInfo> const& document);
        std::shared_ptr<PdfTabInfo> SelectedPdfDocument();
        void SetPageTextSelection(std::shared_ptr<PdfTabInfo> const& document, std::optional<urpdf::TextSelection> selection);
        void RefreshPageTextSelection(std::shared_ptr<PdfTabInfo> const& document, int32_t pageIndex);
        void ClearPageTextSelection(std::shared_ptr<PdfTabInfo> const& document);
        void SetSelectedPageImage(std::shared_ptr<PdfTabInfo> const& document, std::optional<urpdf::PageImageSelection> selection);
        void RefreshPageImageSelection(std::shared_ptr<PdfTabInfo> const& document, int32_t pageIndex);
        void ClearPageImageSelection(std::shared_ptr<PdfTabInfo> const& document);
        void SelectPageWordOrImage(std::shared_ptr<PdfTabInfo> const& document, urpdf::PendingTextPosition target);
        void ResolvePendingImageClick(std::shared_ptr<PdfTabInfo> const& document, int32_t pageIndex);
        bool QueueImageCopy(std::shared_ptr<PdfTabInfo> const& document, urpdf::PageImageSelection selection);
        winrt::fire_and_forget CompleteImageCopy(std::vector<std::uint8_t> pngBytes, DWORD clipboardSequence);
        foundation::IAsyncOperation<storage::StorageFile> PickImageSaveFileAsync(winrt::hstring const& suggestedFileName);
        void QueueImageSave(std::shared_ptr<PdfTabInfo> const& document, urpdf::PageImageSelection selection, storage::StorageFile file);
        winrt::fire_and_forget CompleteImageSave(storage::StorageFile file, std::vector<std::uint8_t> pngBytes);
        void CancelSelectionCopy(std::shared_ptr<PdfTabInfo> const& document) noexcept;
        void ContinueSelectionCopy();
        bool OwnsPageTextPointer(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args) const;
        std::optional<urpdf::PendingTextPosition> PageTextPositionAtPointer(std::shared_ptr<PdfTabInfo> const& document,
            foundation::Point position, bool requireInsidePage = false);
        void UpdatePageTextDrag(foundation::Point position);
        void ScrollPageTextDragAtEdge();
        void EndPageTextDrag(bool released = false);
        void RefreshPageOverlay(xaml::UIElement const& element, urpdf::PageOverlayState::Binding binding);
        void RefreshRealizedPageOverlays();
        void ReleasePageOverlay(xaml::UIElement const& element);
        void ClearPageOverlays(std::uint64_t documentId = 0);
        std::optional<urpdf::PageCoordinateMapping> TryGetPageCoordinateMapping(int32_t pageIndex);
        void TryRecordFirstVisiblePage(std::shared_ptr<PdfTabInfo> const& PdfTab);
        std::vector<PageRenderRequest> BuildRenderQueue(int32_t pageCount, PageViewRange& viewRange);
        void ReleaseSlotsOutsideRange(std::shared_ptr<PdfTabInfo> const& PdfTab, int32_t keepFirst, int32_t keepLast);
        void RestoreSlotsFromCache(std::shared_ptr<PdfTabInfo> const& PdfTab);
        double GetRasterizationScale();
        int GetPageRenderScaleBucket(std::shared_ptr<PdfTabInfo> const& pdfTab, int32_t pageIndex);
        bool ApplyPageBitmap(std::shared_ptr<PdfTabInfo> const& PdfTab, int32_t pageIndex, PageBitmap const& bitmap, int renderScaleBucket);
        void RecordPageRenderMetrics(std::shared_ptr<PdfTabInfo> const& PdfTab, PageRenderMetrics const& metrics) noexcept;
    };
}

namespace winrt::urPDF::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}
