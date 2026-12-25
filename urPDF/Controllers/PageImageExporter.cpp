#include "pch.h"

// Corresponding
#include "Controllers/PageImageExporter.h"

// Project
#include "Pdf/MuPdfDocument.h"
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PdfPageRasterizer.h"

// Standard C++
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

// Windows SDK / WinRT
#include <shobjidl_core.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Storage.Pickers.h>
#include <winrt/Windows.Storage.Streams.h>

namespace pickers = winrt::Windows::Storage::Pickers;
namespace storage = winrt::Windows::Storage;

namespace
{
    // 150 DPI for pages copied or saved as images.
    constexpr double pageExportScale = 150.0 / 72.0;

    winrt::fire_and_forget CompleteImageCopyAsync(
        std::weak_ptr<bool> weakAlive,
        std::shared_ptr<std::atomic<bool>> workCancelled,
        std::vector<std::uint8_t> pngBytes,
        DWORD clipboardSequence)
    {
        try
        {
            if (weakAlive.expired() || !workCancelled || workCancelled->load(std::memory_order_acquire)
                || pngBytes.empty() || clipboardSequence != GetClipboardSequenceNumber())
            {
                co_return;
            }

            using namespace winrt::Windows::Storage::Streams;
            using namespace winrt::Windows::ApplicationModel::DataTransfer;

            InMemoryRandomAccessStream stream;
            DataWriter writer(stream.GetOutputStreamAt(0));
            writer.WriteBytes(pngBytes);
            co_await writer.StoreAsync();
            co_await writer.FlushAsync();
            writer.DetachStream();
            stream.Seek(0);

            if (weakAlive.expired() || workCancelled->load(std::memory_order_acquire)
                || clipboardSequence != GetClipboardSequenceNumber())
            {
                co_return;
            }

            DataPackage data;
            data.RequestedOperation(DataPackageOperation::Copy);
            data.SetBitmap(RandomAccessStreamReference::CreateFromStream(stream));
            Clipboard::SetContent(data);
            Clipboard::Flush();
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: could not copy PDF image to the clipboard.\n");
        }
    }

    winrt::fire_and_forget CompleteImageSaveAsync(
        std::weak_ptr<bool> weakAlive,
        std::shared_ptr<std::atomic<bool>> workCancelled,
        storage::StorageFile file,
        std::vector<std::uint8_t> pngBytes)
    {
        try
        {
            if (weakAlive.expired() || !workCancelled || workCancelled->load(std::memory_order_acquire)
                || !file || pngBytes.empty())
            {
                co_return;
            }
            storage::CachedFileManager::DeferUpdates(file);
            co_await storage::FileIO::WriteBytesAsync(file, pngBytes);
            co_await storage::CachedFileManager::CompleteUpdatesAsync(file);
        }
        catch (...)
        {
            OutputDebugStringW(L"urPDF: could not save PDF image.\n");
        }
    }
}

namespace winrt::urPDF::implementation
{
    PageImageExporter::PageImageExporter(Host host)
        : m_host(std::move(host))
    {
    }

    PageImageExporter::~PageImageExporter()
    {
        Shutdown();
    }

    bool PageImageExporter::IsClosed() const
    {
        return !m_alive || (m_host.isClosed && m_host.isClosed());
    }

    void PageImageExporter::Shutdown() noexcept
    {
        if (!m_alive) { return; }
        m_alive.reset();
        m_contextMenuImage.reset();
        m_host.runtime.reset();
        m_host.workCancelled.reset();
    }

    void PageImageExporter::SetContextMenuTarget(std::shared_ptr<PdfDocumentSession> const& session,
        urpdf::PageImageSelection selection)
    {
        m_contextMenuImage = ContextMenuImageTarget{ session, selection };
    }

    std::optional<ContextMenuImageTarget> PageImageExporter::TakeContextMenuTarget()
    {
        return std::exchange(m_contextMenuImage, std::nullopt);
    }

    bool PageImageExporter::HasContextMenuTarget() const noexcept
    {
        return m_contextMenuImage.has_value();
    }

    void PageImageExporter::ClearContextMenuTarget(std::shared_ptr<PdfDocumentSession> const& session) noexcept
    {
        if (m_contextMenuImage && m_contextMenuImage->session.lock() == session)
        {
            m_contextMenuImage.reset();
        }
    }

    bool PageImageExporter::QueueImageCopy(std::shared_ptr<PdfDocumentSession> const& session,
        urpdf::PageImageSelection selection)
    {
        if (IsClosed() || !session || !m_host.runtime || !m_host.workCancelled
            || m_host.workCancelled->load(std::memory_order_acquire)
            || selection.page < 0 || selection.page >= session->m_pagecount)
        {
            return false;
        }
        auto registration = m_host.runtime->Work().TryRegister();
        if (!registration) { return false; }
        const auto clipboardSequence = GetClipboardSequenceNumber();
        std::weak_ptr<bool> weakAlive = m_alive;
        try
        {
            auto context = m_host.runtime->CloneContext();
            auto cancelled = m_host.workCancelled;
            auto dispatcher = m_host.dispatcher;
            QueueMuPdfWork(std::move(registration),
                [session, context = std::move(context), cancelled, selection]() mutable
                {
                    std::vector<std::uint8_t> png;
                    if (cancelled->load(std::memory_order_acquire)) { return png; }
                    std::lock_guard lock(session->m_documentMutex);
                    if (cancelled->load(std::memory_order_acquire) || !session->m_doc) { return png; }
                    png = urpdf::ExtractPageImagePng(context.get(), session->m_doc, selection.page, selection.imageIndex);
                    return png;
                },
                [weakAlive, cancelled, dispatcher, clipboardSequence]
                (std::optional<std::vector<std::uint8_t>> result, std::exception_ptr error)
                {
                    if (error || !result || result->empty())
                    {
#ifdef _DEBUG
                        OutputDebugStringW(L"urPDF: could not extract PDF image for clipboard.\n");
#endif
                        return;
                    }
                    TryPublishResult(dispatcher, cancelled,
                        [weakAlive, cancelled, clipboardSequence, png = std::move(*result)]() mutable
                        {
                            if (weakAlive.expired() || cancelled->load(std::memory_order_acquire)) { return; }
                            CompleteImageCopyAsync(weakAlive, cancelled, std::move(png), clipboardSequence);
                        });
                });
            return true;
        }
        catch (...)
        {
#ifdef _DEBUG
            OutputDebugStringW(L"urPDF: could not queue PDF image copy.\n");
#endif
            return false;
        }
    }

    foundation::IAsyncOperation<storage::StorageFile> PageImageExporter::PickImageSaveFileAsync(
        winrt::hstring const& suggestedFileName)
    {
        pickers::FileSavePicker picker;
        picker.SuggestedStartLocation(pickers::PickerLocationId::PicturesLibrary);
        picker.SuggestedFileName(suggestedFileName);
        picker.FileTypeChoices().Insert(L"PNG image", winrt::single_threaded_vector<winrt::hstring>({ L".png" }));

        HWND hwnd = m_host.getWindowHandle ? m_host.getWindowHandle() : nullptr;
        if (!hwnd) { throw winrt::hresult_no_interface(); }
        winrt::check_hresult(picker.as<::IInitializeWithWindow>()->Initialize(hwnd));

        return picker.PickSaveFileAsync();
    }

    void PageImageExporter::QueueImageSave(std::shared_ptr<PdfDocumentSession> const& session,
        urpdf::PageImageSelection selection, storage::StorageFile file)
    {
        if (IsClosed() || !session || !file || !m_host.runtime || !m_host.workCancelled
            || m_host.workCancelled->load(std::memory_order_acquire)
            || selection.page < 0 || selection.page >= session->m_pagecount)
        {
            return;
        }
        auto registration = m_host.runtime->Work().TryRegister();
        if (!registration) { return; }
        std::weak_ptr<bool> weakAlive = m_alive;
        try
        {
            auto context = m_host.runtime->CloneContext();
            auto cancelled = m_host.workCancelled;
            auto dispatcher = m_host.dispatcher;
            QueueMuPdfWork(std::move(registration),
                [session, context = std::move(context), cancelled, selection]() mutable
                {
                    std::vector<std::uint8_t> png;
                    if (cancelled->load(std::memory_order_acquire)) { return png; }
                    std::lock_guard lock(session->m_documentMutex);
                    if (cancelled->load(std::memory_order_acquire) || !session->m_doc) { return png; }
                    png = urpdf::ExtractPageImagePng(context.get(), session->m_doc, selection.page, selection.imageIndex);
                    return png;
                },
                [weakAlive, cancelled, dispatcher, file = std::move(file)]
                (std::optional<std::vector<std::uint8_t>> result, std::exception_ptr error) mutable
                {
                    if (error || !result || result->empty())
                    {
#ifdef _DEBUG
                        OutputDebugStringW(L"urPDF: could not extract PDF image for saving.\n");
#endif
                        return;
                    }
                    TryPublishResult(dispatcher, cancelled,
                        [weakAlive, cancelled, file = std::move(file), png = std::move(*result)]() mutable
                        {
                            if (weakAlive.expired() || cancelled->load(std::memory_order_acquire)) { return; }
                            CompleteImageSaveAsync(weakAlive, cancelled, std::move(file), std::move(png));
                        });
                });
        }
        catch (...)
        {
#ifdef _DEBUG
            OutputDebugStringW(L"urPDF: could not queue PDF image save.\n");
#endif
        }
    }

    bool PageImageExporter::QueuePageCopy(std::shared_ptr<PdfDocumentSession> const& session, int pageIndex)
    {
        return QueuePageRender(session, pageIndex, nullptr);
    }

    void PageImageExporter::QueuePageSave(std::shared_ptr<PdfDocumentSession> const& session, int pageIndex,
        storage::StorageFile file)
    {
        if (file) { QueuePageRender(session, pageIndex, std::move(file)); }
    }

    bool PageImageExporter::QueuePageRender(std::shared_ptr<PdfDocumentSession> const& session, int pageIndex,
        storage::StorageFile file)
    {
        if (IsClosed() || !session || !m_host.runtime || !m_host.workCancelled
            || m_host.workCancelled->load(std::memory_order_acquire)
            || pageIndex < 0 || pageIndex >= session->m_pagecount
            || static_cast<std::size_t>(pageIndex) >= session->m_pageBounds.size())
        {
            return false;
        }
        auto registration = m_host.runtime->Work().TryRegister();
        if (!registration) { return false; }
        const auto clipboardSequence = GetClipboardSequenceNumber();
        const auto bounds = session->m_pageBounds[pageIndex];
        const auto rotation = session->m_viewState.rotation;
        std::weak_ptr<bool> weakAlive = m_alive;
        try
        {
            auto context = m_host.runtime->CloneContext();
            auto cancelled = m_host.workCancelled;
            auto dispatcher = m_host.dispatcher;
            QueueMuPdfWork(std::move(registration),
                [session, context = std::move(context), cancelled, pageIndex, bounds, rotation]() mutable
                {
                    std::vector<std::uint8_t> png;
                    if (cancelled->load(std::memory_order_acquire)) { return png; }
                    std::lock_guard lock(session->m_documentMutex);
                    if (cancelled->load(std::memory_order_acquire) || !session->m_doc) { return png; }
                    return RenderPagePng(context.get(), session->m_doc, pageIndex, bounds, rotation, pageExportScale);
                },
                [weakAlive, cancelled, dispatcher, clipboardSequence, file = std::move(file)]
                (std::optional<std::vector<std::uint8_t>> result, std::exception_ptr error) mutable
                {
                    if (error || !result || result->empty())
                    {
#ifdef _DEBUG
                        OutputDebugStringW(L"urPDF: could not render PDF page as an image.\n");
#endif
                        return;
                    }
                    TryPublishResult(dispatcher, cancelled,
                        [weakAlive, cancelled, clipboardSequence, file = std::move(file), png = std::move(*result)]() mutable
                        {
                            if (weakAlive.expired() || cancelled->load(std::memory_order_acquire)) { return; }
                            if (file) { CompleteImageSaveAsync(weakAlive, cancelled, std::move(file), std::move(png)); }
                            else { CompleteImageCopyAsync(weakAlive, cancelled, std::move(png), clipboardSequence); }
                        });
                });
            return true;
        }
        catch (...)
        {
#ifdef _DEBUG
            OutputDebugStringW(L"urPDF: could not queue PDF page image export.\n");
#endif
            return false;
        }
    }
}
