#pragma once

// Project
#include "Pdf/MuPdfRuntime.h"
#include "Rendering/PdfDocumentSession.h"
#include "Startup/WindowCreationOptions.h"

// External libraries
extern "C" {
#include <mupdf/fitz.h>
}

// Standard C++
#include <atomic>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <vector>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

namespace winrt::urPDF::implementation
{
    namespace xaml        = winrt::Microsoft::UI::Xaml;
    namespace controls    = winrt::Microsoft::UI::Xaml::Controls;
    namespace dispatching = winrt::Microsoft::UI::Dispatching;
    namespace foundation  = winrt::Windows::Foundation;
    namespace storage     = winrt::Windows::Storage;

    struct PendingDocumentOpen
    {
        urpdf::WindowCreationOptions document;
        std::optional<winrt::weak_ref<controls::TabViewItem>> targetTab;
    };

    bool IsPdfFile(storage::StorageFile const& file);
    winrt::hstring CurrentDocumentErrorMessage(winrt::hstring fallback = L"The document could not be opened.");

    class DocumentViewportController;
    class PageRenderController;
    class TabController;

    class DocumentOpenController final
    {
    public:
        struct Host
        {
            dispatching::DispatcherQueue dispatcher{ nullptr };
            controls::Grid mainWindowUI{ nullptr };
            controls::Button zoomInButton{ nullptr };
            controls::Button zoomOutButton{ nullptr };
            controls::Button rotateButton{ nullptr };
            std::shared_ptr<urpdf::MuPdfRuntime> runtime;
            std::shared_ptr<std::atomic<bool>> workCancelled;
            DocumentViewportController* viewportController{ nullptr };
            PageRenderController* renderController{ nullptr };
            TabController* tabController{ nullptr };

            std::function<bool()> isClosed;
            std::function<HWND()> getWindowHandle;
            std::function<std::uint64_t()> allocateDocumentId;
            std::function<void()> updateTitleBarPassthroughRegions;
            std::function<void(PendingDocumentOpen)> beginResolvePathOpen;
            std::function<void(winrt::hstring)> showOpenError;
        };

        explicit DocumentOpenController(Host host);
        ~DocumentOpenController();

        DocumentOpenController(DocumentOpenController const&) = delete;
        DocumentOpenController& operator=(DocumentOpenController const&) = delete;

        void Shutdown() noexcept;
        void SetTabController(TabController* tabController) noexcept;

        bool IsOpeningDocument() const noexcept;
        bool HasLoadingSession() const noexcept;
        bool IsBusyOpening() const noexcept;

        void QueueInitialDocument(urpdf::WindowCreationOptions const& options);
        void OpenDocument(urpdf::WindowCreationOptions const& document,
            std::optional<winrt::weak_ref<controls::TabViewItem>> targetTab = std::nullopt);
        void ProcessPendingOpens();
        void SchedulePendingOpens();
        void CompletePathResolution(PendingDocumentOpen request, storage::StorageFile file, winrt::hstring errorMessage);

        foundation::IAsyncOperation<storage::StorageFile> PickPdfFileAsync();

        bool QueueDocumentError(winrt::hstring title, winrt::hstring message);
        controls::ContentDialog PrepareNextDocumentErrorDialog();
        void FinishDocumentErrorDialog();
        void ClearDocumentErrorQueue();

    private:
        bool IsClosed() const;
        bool TryBeginDocumentOpen();
        void EndDocumentOpen();
        void OpenPdfFileAsync(PendingDocumentOpen request);
        void CompleteDocumentOpen(std::shared_ptr<PdfDocumentSession> const& session, std::uint64_t generation,
            int pagecount, std::vector<fz_rect> pageBounds, std::exception_ptr error);

        Host m_host;
        std::shared_ptr<bool> m_alive{ std::make_shared<bool>(true) };
        bool m_isOpeningDocument{ false };
        std::shared_ptr<PdfDocumentSession> m_loadingSession;
        std::optional<winrt::weak_ref<controls::TabViewItem>> m_loadingTargetTab;
        std::deque<PendingDocumentOpen> m_pendingOpens;
        bool m_isResolvingPendingOpen{ false };
        bool m_pendingOpensQueued{ false };
        struct DocumentError
        {
            winrt::hstring title;
            winrt::hstring message;
        };
        controls::ContentDialog m_documentErrorDialog{ nullptr };
        std::list<DocumentError> m_documentErrors;
    };
}
