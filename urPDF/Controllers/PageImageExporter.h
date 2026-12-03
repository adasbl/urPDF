#pragma once

// Project
#include "Core/PageImages.h"
#include "Pdf/MuPdfRuntime.h"
#include "Rendering/PdfDocumentSession.h"

// Standard C++
#include <atomic>
#include <functional>
#include <memory>
#include <optional>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Microsoft.UI.Dispatching.h>

namespace winrt::urPDF::implementation
{
    namespace dispatching = winrt::Microsoft::UI::Dispatching;
    namespace foundation  = winrt::Windows::Foundation;
    namespace storage     = winrt::Windows::Storage;

    struct ContextMenuImageTarget
    {
        std::weak_ptr<PdfDocumentSession> session;
        urpdf::PageImageSelection selection;
    };

    class PageImageExporter final
    {
    public:
        struct Host
        {
            dispatching::DispatcherQueue dispatcher{ nullptr };
            std::shared_ptr<urpdf::MuPdfRuntime> runtime;
            std::shared_ptr<std::atomic<bool>> workCancelled;

            std::function<bool()> isClosed;
            std::function<HWND()> getWindowHandle;
        };

        explicit PageImageExporter(Host host);
        ~PageImageExporter();

        PageImageExporter(PageImageExporter const&) = delete;
        PageImageExporter& operator=(PageImageExporter const&) = delete;

        void Shutdown() noexcept;

        void SetContextMenuTarget(std::shared_ptr<PdfDocumentSession> const& session, urpdf::PageImageSelection selection);
        std::optional<ContextMenuImageTarget> TakeContextMenuTarget();
        bool HasContextMenuTarget() const noexcept;
        void ClearContextMenuTarget(std::shared_ptr<PdfDocumentSession> const& session) noexcept;

        bool QueueImageCopy(std::shared_ptr<PdfDocumentSession> const& session, urpdf::PageImageSelection selection);
        foundation::IAsyncOperation<storage::StorageFile> PickImageSaveFileAsync(winrt::hstring const& suggestedFileName);
        void QueueImageSave(std::shared_ptr<PdfDocumentSession> const& session, urpdf::PageImageSelection selection,
            storage::StorageFile file);

    private:
        bool IsClosed() const;

        Host m_host;
        std::shared_ptr<bool> m_alive{ std::make_shared<bool>(true) };
        std::optional<ContextMenuImageTarget> m_contextMenuImage;
    };
}
