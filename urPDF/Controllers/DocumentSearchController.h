#pragma once

// Project
#include "Core/DocumentViewState.h"
#include "Core/PageSearch.h"
#include "Pdf/MuPdfRuntime.h"
#include "Rendering/PdfDocumentSession.h"

// Standard C++
#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>

namespace winrt::urPDF::implementation
{
    namespace xaml        = winrt::Microsoft::UI::Xaml;
    namespace controls    = winrt::Microsoft::UI::Xaml::Controls;
    namespace dispatching = winrt::Microsoft::UI::Dispatching;

    class PageOverlayController;

    class DocumentSearchController final
    {
    public:
        struct Host
        {
            dispatching::DispatcherQueue dispatcher{ nullptr };
            controls::Border searchBar{ nullptr };
            controls::TextBox searchTextBox{ nullptr };
            controls::TextBlock searchStatusText{ nullptr };
            controls::ProgressRing searchProgressRing{ nullptr };
            controls::Button searchPreviousButton{ nullptr };
            controls::Button searchNextButton{ nullptr };
            controls::Button searchButton{ nullptr };
            controls::ScrollViewer pdfScrollViewer{ nullptr };
            controls::Grid settingsOverlay{ nullptr };
            winrt::Microsoft::UI::Xaml::UIElement printOverlay{ nullptr };
            controls::Frame rootFrame{ nullptr };
            std::shared_ptr<urpdf::MuPdfRuntime> runtime;
            std::shared_ptr<std::atomic<bool>> workCancelled;
            PageOverlayController* overlayController{ nullptr };

            std::function<void()> notifyNavigation;
            std::function<bool()> isClosed;
            std::function<std::shared_ptr<PdfDocumentSession>()> selectedSession;
            std::function<bool(std::shared_ptr<PdfDocumentSession> const&, std::uint64_t)> ownsDocument;
            std::function<std::optional<int32_t>(std::shared_ptr<PdfDocumentSession> const&)> visiblePageNumber;
            std::function<void(std::shared_ptr<PdfDocumentSession> const&, std::vector<urpdf::PageRect>&, urpdf::ViewportGeometry&)> readViewGeometry;
        };

        explicit DocumentSearchController(Host host);
        ~DocumentSearchController();

        DocumentSearchController(DocumentSearchController const&) = delete;
        DocumentSearchController& operator=(DocumentSearchController const&) = delete;

        void Shutdown() noexcept;

        void CancelPendingSearchDebounce(std::shared_ptr<PdfDocumentSession> const& session = nullptr) noexcept;
        void CancelActiveSearchSession(std::shared_ptr<PdfDocumentSession> const& session) noexcept;
        void ResetPendingDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session) noexcept;
        void SyncSearchBarToDocument(std::shared_ptr<PdfDocumentSession> const& session);
        bool IsFocusInsideSearchBar() const;
        bool CanUseDocumentSearch();
        void OpenSearchBar();
        void CloseSearchBar();
        void SearchFor(std::wstring_view query);

        void HandleSearchButtonClick();
        void HandleFindInDocumentAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void HandleFindNextAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void HandleFindPreviousAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args);
        void HandleSearchTextChanged();
        void HandleSearchTextBoxKeyDown(xaml::Input::KeyRoutedEventArgs const& args);
        void HandleSearchPreviousButtonClick();
        void HandleSearchNextButtonClick();
        void HandleSearchCloseButtonClick();

    private:
        struct PageSearchBatch
        {
            int32_t pageIndex{ 0 };
            std::vector<urpdf::SearchMatch> matches;
        };

        bool IsClosed() const;
        void ScheduleDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session, std::wstring query);
        void ExecutePendingDebouncedSearch();
        void TriggerImmediateDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session, std::wstring_view query);
        void StartDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session, std::wstring_view query);
        void ClearDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session);
        void CloseDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session);
        void ApplyDocumentSearchBatch(std::weak_ptr<PdfDocumentSession> const& weakSession, std::uint64_t documentId,
            std::uint64_t requestId, std::vector<PageSearchBatch> batches);
        void CompleteDocumentSearch(std::weak_ptr<PdfDocumentSession> const& weakSession, std::uint64_t documentId,
            std::uint64_t requestId, bool completed, std::exception_ptr error);
        int32_t CurrentSearchPageIndex(std::shared_ptr<PdfDocumentSession> const& session);
        void ScrollToSearchMatch(std::shared_ptr<PdfDocumentSession> const& session, urpdf::SearchMatch const& match);
        void NavigateToNextSearchMatch(std::shared_ptr<PdfDocumentSession> const& session);
        void NavigateToPreviousSearchMatch(std::shared_ptr<PdfDocumentSession> const& session);
        void UpdateSearchBarStatus(std::shared_ptr<PdfDocumentSession> const& session);

        Host m_host;
        std::shared_ptr<bool> m_alive{ std::make_shared<bool>(true) };
        dispatching::DispatcherQueueTimer m_searchDebounceTimer{ nullptr };
        std::weak_ptr<PdfDocumentSession> m_pendingSearchSession;
        std::wstring m_pendingSearchQuery;
        bool m_isSyncingSearchText{ false };
    };
}
