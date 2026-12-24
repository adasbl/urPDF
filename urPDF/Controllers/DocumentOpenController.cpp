#include "pch.h"

// Corresponding
#include "Controllers/DocumentOpenController.h"

// Project
#include "Controllers/DocumentViewportController.h"
#include "Controllers/TabController.h"
#include "Core/BackgroundWork.h"
#include "Pdf/MuPdfDocument.h"
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PageRenderController.h"

// Standard C++
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

// Windows SDK / WinRT
#include <shobjidl_core.h>
#include <winrt/Windows.Storage.Pickers.h>

namespace pickers = winrt::Windows::Storage::Pickers;

namespace
{
    struct DocumentLayoutResult
    {
        int pagecount{ 0 };
        std::vector<fz_rect> pageBounds;
    };
}

namespace winrt::urPDF::implementation
{
    bool IsPdfPath(std::wstring_view path)
    {
        std::wstring extension = std::filesystem::path{ path }.extension().wstring();
        std::transform(extension.begin(), extension.end(), extension.begin(),
            [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
        return extension == L".pdf";
    }

    bool IsPdfFile(storage::StorageFile const& file)
    {
        std::wstring fileType{ file.FileType() };
        std::transform(fileType.begin(), fileType.end(), fileType.begin(),
            [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
        return fileType == L".pdf";
    }

    winrt::hstring CurrentDocumentErrorMessage(winrt::hstring fallback)
    {
        try { throw; }
        catch (winrt::hresult_error const& error) { return error.message(); }
        catch (std::exception const& error) { return winrt::to_hstring(error.what()); }
        catch (...) { return fallback; }
    }

    DocumentOpenController::DocumentOpenController(Host host)
        : m_host(std::move(host))
    {
    }

    DocumentOpenController::~DocumentOpenController()
    {
        Shutdown();
    }

    void DocumentOpenController::SetTabController(TabController* tabController) noexcept
    {
        m_host.tabController = tabController;
    }

    bool DocumentOpenController::IsClosed() const
    {
        return !m_alive || (m_host.isClosed && m_host.isClosed());
    }

    void DocumentOpenController::Shutdown() noexcept
    {
        if (!m_alive) { return; }
        m_alive.reset();
        if (m_loadingSession)
        {
            m_loadingSession->CancelWork(false);
        }
        m_loadingSession.reset();
        m_loadingTargetTab.reset();
        m_pendingOpens.clear();
        try { if (m_documentErrorDialog) { m_documentErrorDialog.Hide(); } } catch (...) {}
        ClearDocumentErrorQueue();
        m_host.viewportController = nullptr;
        m_host.renderController = nullptr;
        m_host.tabController = nullptr;
        m_host.runtime.reset();
        m_host.workCancelled.reset();
    }

    bool DocumentOpenController::IsOpeningDocument() const noexcept
    {
        return m_isOpeningDocument;
    }

    bool DocumentOpenController::HasLoadingSession() const noexcept
    {
        return m_loadingSession != nullptr;
    }

    bool DocumentOpenController::IsBusyOpening() const noexcept
    {
        return m_isOpeningDocument || m_loadingSession != nullptr;
    }

    void DocumentOpenController::QueueInitialDocument(urpdf::WindowCreationOptions const& options)
    {
        if (options.file || !options.filePath.empty())
        {
            m_pendingOpens.push_back({ options });
        }
    }

    foundation::IAsyncOperation<storage::StorageFile> DocumentOpenController::PickPdfFileAsync()
    {
        pickers::FileOpenPicker filePicker;
        filePicker.FileTypeFilter().Append(L".pdf");

        HWND hwnd = m_host.getWindowHandle ? m_host.getWindowHandle() : nullptr;
        if (!hwnd) { throw winrt::hresult_no_interface(); }
        winrt::check_hresult(filePicker.as<::IInitializeWithWindow>()->Initialize(hwnd));

        return filePicker.PickSingleFileAsync();
    }

    bool DocumentOpenController::QueueDocumentError(winrt::hstring title, winrt::hstring message)
    {
        if (IsClosed()) { return false; }
        m_documentErrors.push_back({ std::move(title), std::move(message) });
        return m_documentErrors.size() == 1;
    }

    controls::ContentDialog DocumentOpenController::PrepareNextDocumentErrorDialog()
    {
        if (IsClosed() || m_documentErrors.empty() || !m_host.mainWindowUI) { return nullptr; }
        auto xamlRoot = m_host.mainWindowUI.XamlRoot();
        if (!xamlRoot) { return nullptr; }
        auto const& error = m_documentErrors.front();
        m_documentErrorDialog = controls::ContentDialog();
        m_documentErrorDialog.XamlRoot(xamlRoot);
        m_documentErrorDialog.Title(winrt::box_value(error.title));
        m_documentErrorDialog.Content(winrt::box_value(error.message));
        m_documentErrorDialog.CloseButtonText(L"OK");
        return m_documentErrorDialog;
    }

    void DocumentOpenController::FinishDocumentErrorDialog()
    {
        m_documentErrorDialog = nullptr;
        if (!m_documentErrors.empty())
        {
            m_documentErrors.pop_front();
        }
    }

    void DocumentOpenController::ClearDocumentErrorQueue()
    {
        m_documentErrorDialog = nullptr;
        m_documentErrors.clear();
    }

    void DocumentOpenController::OpenDocument(urpdf::WindowCreationOptions const& document,
        std::optional<winrt::weak_ref<controls::TabViewItem>> targetTab)
    {
        if (IsClosed() || (!document.file && document.filePath.empty())) { return; }
        m_pendingOpens.push_back({ document, std::move(targetTab) });
        ProcessPendingOpens();
    }

    void DocumentOpenController::ProcessPendingOpens()
    {
        while (!IsClosed() && m_host.tabController && m_host.tabController->IsTabViewLoaded()
            && !m_isOpeningDocument && !m_loadingSession && !m_pendingOpens.empty())
        {
            auto request = std::move(m_pendingOpens.front());
            m_pendingOpens.pop_front();
            OpenPdfFileAsync(std::move(request));
        }
    }

    void DocumentOpenController::SchedulePendingOpens()
    {
        if (IsClosed() || m_pendingOpensQueued || m_pendingOpens.empty() || !m_host.dispatcher) { return; }
        std::weak_ptr<bool> weakAlive = m_alive;
        m_pendingOpensQueued = m_host.dispatcher.TryEnqueue(dispatching::DispatcherQueuePriority::Low,
            [this, weakAlive]
            {
                if (weakAlive.expired()) { return; }
                m_pendingOpensQueued = false;
                ProcessPendingOpens();
            });
    }

    bool DocumentOpenController::TryBeginDocumentOpen()
    {
        if (IsClosed() || !m_host.workCancelled
            || m_host.workCancelled->load(std::memory_order_acquire) || m_isOpeningDocument)
        {
            return false;
        }

        if (m_host.viewportController) { m_host.viewportController->SavePresentedViewState(); }
        if (m_host.renderController) { m_host.renderController->CancelPendingZoomRender(); }
        m_isOpeningDocument = true;
        if (m_host.updateTitleBarPassthroughRegions) { m_host.updateTitleBarPassthroughRegions(); }
        if (m_host.viewportController) { m_host.viewportController->SuspendZoomForDocumentOpen(); }
        if (m_host.updateDocumentToolbar) { m_host.updateDocumentToolbar(); }
        return true;
    }

    void DocumentOpenController::EndDocumentOpen()
    {
        if (m_host.viewportController) { m_host.viewportController->ResumeZoomAfterDocumentOpen(); }
        m_isOpeningDocument = false;
        if (m_host.updateTitleBarPassthroughRegions) { m_host.updateTitleBarPassthroughRegions(); }
        if (m_host.updateDocumentToolbar) { m_host.updateDocumentToolbar(); }
        if (m_host.renderController) { m_host.renderController->RequestDpiRefreshIfPending(); }
        SchedulePendingOpens();
    }

    void DocumentOpenController::OpenPdfFileAsync(PendingDocumentOpen request)
    {
        winrt::hstring filePath;
        winrt::hstring fileName;
        bool validPdf = false;
        if (auto const& file = request.document.file)
        {
            filePath = file.Path();
            fileName = file.Name();
            validPdf = IsPdfFile(file);
        }
        else
        {
            filePath = request.document.filePath;
            const std::filesystem::path parsedPath{ std::wstring_view{ filePath } };
            const std::wstring leaf = parsedPath.filename().wstring();
            fileName = leaf.empty() ? filePath : winrt::hstring{ leaf };
            validPdf = IsPdfPath(std::wstring_view{ filePath });
        }

        if (filePath.empty()) { return; }
        if (!validPdf)
        {
            if (m_host.showOpenError) { m_host.showOpenError(L"Please select a PDF document."); }
            return;
        }
        if (!TryBeginDocumentOpen()) { return; }
        winrt::hstring errorMessage;
        try
        {
            if (!m_host.runtime)
            {
                EndDocumentOpen();
                return;
            }
            auto registration = m_host.runtime->Work().TryRegister();
            if (!registration)
            {
                EndDocumentOpen();
                return;
            }
            const auto openStartedAt = m_host.renderController && m_host.renderController->Diagnostics().Enabled()
                ? std::optional{ std::chrono::steady_clock::now() } : std::nullopt;
            auto session = std::make_shared<PdfDocumentSession>(m_host.runtime, winrt::to_string(filePath));
            m_loadingSession = session;
            m_loadingTargetTab = std::move(request.targetTab);
            session->m_renderMetrics.openStartedAt = openStartedAt;
            session->m_documentId = m_host.allocateDocumentId ? m_host.allocateDocumentId() : 0;
            session->m_fileName = std::move(fileName);
            session->m_openedFilePath = std::move(filePath);
            const auto generation = session->m_renderGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
            auto context = session->m_runtime->CloneContext();
            auto weakSession = std::weak_ptr<PdfDocumentSession>(session);
            auto cancelled = m_host.workCancelled;
            auto dispatcher = m_host.dispatcher;
            std::weak_ptr<bool> weakAlive = m_alive;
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
                [this, weakAlive, weakSession, cancelled, dispatcher, generation]
                (std::optional<DocumentLayoutResult> result, std::exception_ptr error)
                {
                    auto layout = result ? std::move(*result) : DocumentLayoutResult{};
                    TryPublishResult(dispatcher, cancelled,
                        [this, weakAlive, weakSession, cancelled, generation, layout = std::move(layout), error]() mutable
                        {
                            if (weakAlive.expired() || cancelled->load(std::memory_order_acquire)) { return; }
                            if (auto session = weakSession.lock())
                            {
                                CompleteDocumentOpen(session, generation, layout.pagecount, std::move(layout.pageBounds), error);
                            }
                        });
                });
        }
        catch (...)
        {
            errorMessage = CurrentDocumentErrorMessage();
            m_loadingSession.reset();
            m_loadingTargetTab.reset();
            EndDocumentOpen();
        }
        if (!errorMessage.empty() && m_host.showOpenError) { m_host.showOpenError(std::move(errorMessage)); }
    }

    void DocumentOpenController::CompleteDocumentOpen(std::shared_ptr<PdfDocumentSession> const& session,
        std::uint64_t generation, int pagecount, std::vector<fz_rect> pageBounds, std::exception_ptr error)
    {
        if (IsClosed() || m_loadingSession != session) { return; }
        m_loadingSession.reset();
        auto requestedTarget = std::exchange(m_loadingTargetTab, std::nullopt);
        if (session->m_renderGeneration.load(std::memory_order_acquire) != generation)
        {
            EndDocumentOpen();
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

            if (m_host.tabController)
            {
                m_host.tabController->PresentOpenedSession(session, requestedTarget, loadingTabItem);
            }
            EndDocumentOpen();
            if (m_host.viewportController && !m_host.viewportController->IsViewStatePending() && m_host.renderController)
            {
                m_host.renderController->RenderVisiblePagesAsync();
            }
        }
        catch (...)
        {
            errorMessage = CurrentDocumentErrorMessage();
            ++session->m_renderGeneration;
            if (loadingTabItem && m_host.tabController)
            {
                m_host.tabController->CloseFailedOpeningTab(loadingTabItem);
            }
            EndDocumentOpen();
        }
        if (!errorMessage.empty() && m_host.showOpenError) { m_host.showOpenError(std::move(errorMessage)); }
    }
}
