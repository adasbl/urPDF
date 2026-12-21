#include "pch.h"

// Corresponding
#include "Controllers/DocumentSearchController.h"

// Project
#include "Controllers/UiFocusHelpers.h"
#include "Pdf/MuPdfDocument.h"
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PageOverlayController.h"

// Standard C++
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <utility>

// Windows SDK / WinRT
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>

namespace
{
    constexpr auto SearchDebounce = std::chrono::milliseconds(200);
    constexpr std::size_t SearchPublishBatchPages = 8;

    struct DocumentSearchResult
    {
        bool completed{ false };
    };
}

namespace winrt::urPDF::implementation
{
    DocumentSearchController::DocumentSearchController(Host host)
        : m_host(std::move(host))
    {
        if (m_host.dispatcher)
        {
            std::weak_ptr<bool> weakAlive = m_alive;
            m_searchDebounceTimer = m_host.dispatcher.CreateTimer();
            m_searchDebounceTimer.IsRepeating(false);
            m_searchDebounceTimer.Interval(SearchDebounce);
            m_searchDebounceTimer.Tick([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired())
                {
                    ExecutePendingDebouncedSearch();
                }
            });
        }
    }

    DocumentSearchController::~DocumentSearchController()
    {
        Shutdown();
    }

    bool DocumentSearchController::IsClosed() const
    {
        return !m_alive || (m_host.isClosed && m_host.isClosed());
    }

    void DocumentSearchController::Shutdown() noexcept
    {
        if (!m_alive) { return; }
        m_alive.reset();
        CancelPendingSearchDebounce();
        m_searchDebounceTimer = nullptr;
        m_host.overlayController = nullptr;
        m_host.runtime.reset();
        m_host.workCancelled.reset();
    }

    void DocumentSearchController::CancelPendingSearchDebounce(std::shared_ptr<PdfDocumentSession> const& session) noexcept
    {
        if (session && m_pendingSearchSession.lock() != session) { return; }
        if (m_searchDebounceTimer)
        {
            try { m_searchDebounceTimer.Stop(); } catch (...) {}
        }
        m_pendingSearchSession.reset();
        m_pendingSearchQuery.clear();
    }

    void DocumentSearchController::CancelActiveSearchSession(std::shared_ptr<PdfDocumentSession> const& session) noexcept
    {
        if (session) { session->CancelActiveSearch(); }
    }

    void DocumentSearchController::ScheduleDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session, std::wstring query)
    {
        if (IsClosed() || !session || !m_host.ownsDocument || !m_host.ownsDocument(session, session->m_documentId)) { return; }
        session->m_searchDraftQuery = query;
        if (urpdf::IsBlankSearchQuery(query))
        {
            ClearDocumentSearch(session);
            return;
        }
        if (m_searchDebounceTimer)
        {
            m_searchDebounceTimer.Stop();
            m_pendingSearchSession = session;
            m_pendingSearchQuery = std::move(query);
            m_searchDebounceTimer.Start();
            return;
        }
        StartDocumentSearch(session, query);
    }

    void DocumentSearchController::ExecutePendingDebouncedSearch()
    {
        auto session = m_pendingSearchSession.lock();
        auto query = std::move(m_pendingSearchQuery);
        m_pendingSearchSession.reset();
        m_pendingSearchQuery.clear();
        if (IsClosed() || !session || !m_host.ownsDocument || !m_host.ownsDocument(session, session->m_documentId)) { return; }
        StartDocumentSearch(session, query);
    }

    void DocumentSearchController::TriggerImmediateDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session, std::wstring_view query)
    {
        if (IsClosed() || !session || !m_host.ownsDocument || !m_host.ownsDocument(session, session->m_documentId)) { return; }
        CancelPendingSearchDebounce(session);
        session->m_searchDraftQuery.assign(query);

        if (urpdf::IsBlankSearchQuery(query))
        {
            ClearDocumentSearch(session);
            return;
        }

        if (session->m_search.Query() == query)
        {
            const auto state = session->m_search.State();
            if (state == urpdf::SearchStatus::ready)
            {
                NavigateToNextSearchMatch(session);
                return;
            }
            if (state == urpdf::SearchStatus::searching)
            {
                if (session->m_search.MatchCount() > 0)
                {
                    NavigateToNextSearchMatch(session);
                }
                return;
            }
        }

        StartDocumentSearch(session, query);
    }

    void DocumentSearchController::StartDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session, std::wstring_view query)
    {
        if (IsClosed() || !m_host.workCancelled || m_host.workCancelled->load(std::memory_order_acquire)
            || !m_host.runtime || !session || !session->m_layoutLoaded || !session->m_doc
            || !m_host.ownsDocument || !m_host.ownsDocument(session, session->m_documentId))
        {
            return;
        }

        CancelPendingSearchDebounce(session);
        session->m_searchDraftQuery.assign(query);

        if (urpdf::IsBlankSearchQuery(query))
        {
            ClearDocumentSearch(session);
            return;
        }

        CancelActiveSearchSession(session);

        if (session->m_pagecount <= 0)
        {
            if (const auto requestId = session->m_search.BeginSearch(query))
            {
                session->m_search.Complete(*requestId, true, false);
            }
            if (m_host.overlayController) { m_host.overlayController->RefreshAllSearchHighlights(session); }
            UpdateSearchBarStatus(session);
            return;
        }

        auto registration = m_host.runtime->Work().TryRegister();
        if (!registration) { return; }

        const auto requestIdOpt = session->m_search.BeginSearch(query);
        if (!requestIdOpt)
        {
            if (m_host.overlayController) { m_host.overlayController->RefreshAllSearchHighlights(session); }
            UpdateSearchBarStatus(session);
            return;
        }
        const std::uint64_t requestId = *requestIdOpt;

        auto sessionCancelled = std::make_shared<std::atomic<bool>>(false);
        session->m_searchCancelled = sessionCancelled;
        if (m_host.overlayController) { m_host.overlayController->RefreshAllSearchHighlights(session); }
        UpdateSearchBarStatus(session);

        const std::uint64_t documentId = session->m_documentId;
        const int pageCount = session->m_pagecount;
        const auto weakSession = std::weak_ptr<PdfDocumentSession>(session);
        std::weak_ptr<bool> weakAlive = m_alive;

        try
        {
            std::string utf8Needle = winrt::to_string(query);
            auto context = m_host.runtime->CloneContext();
            auto windowCancelled = m_host.workCancelled;
            auto dispatcher = m_host.dispatcher;

            QueueMuPdfWork(std::move(registration),
                [this, session, context = std::move(context), windowCancelled, sessionCancelled, dispatcher,
                 weakAlive, weakSession, documentId, requestId, pageCount, utf8Needle = std::move(utf8Needle)]() mutable
                {
                    DocumentSearchResult result;
                    std::vector<PageSearchBatch> pendingBatch;
                    pendingBatch.reserve(SearchPublishBatchPages);
                    bool publishedAny = false;

                    auto flushBatch = [&]() noexcept -> bool
                    {
                        if (pendingBatch.empty()) { return true; }
                        if (windowCancelled->load(std::memory_order_acquire)
                            || sessionCancelled->load(std::memory_order_acquire))
                        {
                            return false;
                        }
                        auto batchToPublish = std::move(pendingBatch);
                        pendingBatch.clear();
                        publishedAny = true;
                        return TryPublishResult(dispatcher, windowCancelled,
                            [this, weakAlive, weakSession, windowCancelled, sessionCancelled, documentId, requestId,
                             batch = std::move(batchToPublish)]() mutable
                            {
                                if (weakAlive.expired() || IsClosed()
                                    || windowCancelled->load(std::memory_order_acquire)
                                    || sessionCancelled->load(std::memory_order_acquire))
                                {
                                    return;
                                }
                                ApplyDocumentSearchBatch(weakSession, documentId, requestId, std::move(batch));
                            });
                    };

                    for (int pageIndex = 0; pageIndex < pageCount; ++pageIndex)
                    {
                        if (windowCancelled->load(std::memory_order_acquire)
                            || sessionCancelled->load(std::memory_order_acquire))
                        {
                            return result;
                        }

                        // Release m_documentMutex between pages so rendering and page interaction stay responsive.
                        // Intentionally independent of m_renderGeneration (zoom/rotation/DPI do not alter text).
                        std::vector<urpdf::SearchMatch> pageMatches;
                        {
                            std::lock_guard lock(session->m_documentMutex);
                            if (windowCancelled->load(std::memory_order_acquire)
                                || sessionCancelled->load(std::memory_order_acquire)
                                || !session->m_doc)
                            {
                                return result;
                            }
                            pageMatches = urpdf::SearchPage(context.get(), session->m_doc, pageIndex, utf8Needle.c_str());
                        }

                        if (!pageMatches.empty())
                        {
                            pendingBatch.push_back(PageSearchBatch{ pageIndex, std::move(pageMatches) });
                            if (!publishedAny || pendingBatch.size() >= SearchPublishBatchPages)
                            {
                                if (!flushBatch()) { return result; }
                            }
                        }
                    }

                    if (!flushBatch()) { return result; }
                    if (windowCancelled->load(std::memory_order_acquire)
                        || sessionCancelled->load(std::memory_order_acquire))
                    {
                        return result;
                    }

                    result.completed = true;
                    return result;
                },
                [this, weakAlive, weakSession, windowCancelled, sessionCancelled, dispatcher, documentId, requestId]
                (std::optional<DocumentSearchResult> result, std::exception_ptr error)
                {
                    if (sessionCancelled->load(std::memory_order_acquire)) { return; }
                    const bool completed = result && result->completed;
                    TryPublishResult(dispatcher, windowCancelled,
                        [this, weakAlive, weakSession, windowCancelled, sessionCancelled, documentId, requestId, completed, error]() mutable
                        {
                            if (weakAlive.expired() || IsClosed()
                                || windowCancelled->load(std::memory_order_acquire)
                                || sessionCancelled->load(std::memory_order_acquire))
                            {
                                return;
                            }
                            CompleteDocumentSearch(weakSession, documentId, requestId, completed, error);
                        });
                });
        }
        catch (...)
        {
            CompleteDocumentSearch(weakSession, documentId, requestId, false, std::current_exception());
        }
    }

    void DocumentSearchController::ClearDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session) { return; }
        CancelPendingSearchDebounce(session);
        session->ResetSearchSession();
        session->m_searchDraftQuery.clear();
        if (m_host.overlayController) { m_host.overlayController->RefreshAllSearchHighlights(session); }
        UpdateSearchBarStatus(session);
    }

    void DocumentSearchController::CloseDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session) { return; }
        session->m_searchBarOpen = false;
        ClearDocumentSearch(session);
    }

    void DocumentSearchController::ResetPendingDocumentSearch(std::shared_ptr<PdfDocumentSession> const& session) noexcept
    {
        if (!session) { return; }
        CancelPendingSearchDebounce(session);
        CancelActiveSearchSession(session);
        session->m_search.ResetPending();
    }

    void DocumentSearchController::ApplyDocumentSearchBatch(std::weak_ptr<PdfDocumentSession> const& weakSession, std::uint64_t documentId,
        std::uint64_t requestId, std::vector<PageSearchBatch> batches)
    {
        if (IsClosed()) { return; }
        auto session = weakSession.lock();
        if (!m_host.ownsDocument || !m_host.ownsDocument(session, documentId)) { return; }
        if (session->m_search.State() != urpdf::SearchStatus::searching
            || session->m_search.RequestId() != requestId)
        {
            return;
        }

        const int32_t currentPage = CurrentSearchPageIndex(session);
        bool reachedCurrentOrLater = false;
        std::vector<int32_t> updatedPages;
        updatedPages.reserve(batches.size());

        for (auto& batch : batches)
        {
            const bool hadMatches = !batch.matches.empty();
            if (session->m_search.AppendPageMatches(requestId, batch.pageIndex, std::move(batch.matches)) && hadMatches)
            {
                updatedPages.push_back(batch.pageIndex);
                if (batch.pageIndex >= currentPage)
                {
                    reachedCurrentOrLater = true;
                }
            }
        }

        bool selectedNow = false;
        if (!session->m_search.ActiveMatchIndex() && reachedCurrentOrLater)
        {
            selectedNow = session->m_search.SelectInitialMatch(currentPage).has_value();
        }

        if (m_host.overlayController)
        {
            for (int32_t pageIndex : updatedPages)
            {
                m_host.overlayController->RefreshSearchHighlights(session, pageIndex);
            }
        }

        if (selectedNow)
        {
            if (auto const* active = session->m_search.ActiveMatch())
            {
                ScrollToSearchMatch(session, *active);
            }
        }

        UpdateSearchBarStatus(session);
    }

    void DocumentSearchController::CompleteDocumentSearch(std::weak_ptr<PdfDocumentSession> const& weakSession, std::uint64_t documentId,
        std::uint64_t requestId, bool completed, std::exception_ptr error)
    {
        if (IsClosed()) { return; }
        auto session = weakSession.lock();
        if (!m_host.ownsDocument || !m_host.ownsDocument(session, documentId)) { return; }
        if (!session->m_search.Complete(requestId, completed, error != nullptr))
        {
            return;
        }

        session->m_searchCancelled.reset();

        if (session->m_search.State() == urpdf::SearchStatus::ready)
        {
            if (!session->m_search.ActiveMatchIndex() && session->m_search.MatchCount() > 0)
            {
                const int32_t currentPage = CurrentSearchPageIndex(session);
                if (session->m_search.SelectInitialMatch(currentPage))
                {
                    if (auto const* active = session->m_search.ActiveMatch())
                    {
                        if (m_host.overlayController) { m_host.overlayController->RefreshSearchHighlights(session, active->pageIndex); }
                        ScrollToSearchMatch(session, *active);
                    }
                }
            }
        }
        else if (m_host.overlayController)
        {
            m_host.overlayController->RefreshAllSearchHighlights(session);
        }

        UpdateSearchBarStatus(session);
    }

    int32_t DocumentSearchController::CurrentSearchPageIndex(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session) { return 0; }
        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (session == activeSession && m_host.visiblePageNumber)
        {
            if (const auto visible = m_host.visiblePageNumber(session))
            {
                return (std::max)(*visible - 1, 0);
            }
        }
        return (std::max)(session->m_currentPageIndex - 1, 0);
    }

    void DocumentSearchController::ScrollToSearchMatch(std::shared_ptr<PdfDocumentSession> const& session, urpdf::SearchMatch const& match)
    {
        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (IsClosed() || !session || session != activeSession || !m_host.readViewGeometry) { return; }
        if (match.pageIndex < 0
            || static_cast<std::size_t>(match.pageIndex) >= session->m_pageBounds.size())
        {
            return;
        }

        std::vector<urpdf::PageRect> pages;
        urpdf::ViewportGeometry viewport;
        m_host.readViewGeometry(session, pages, viewport);
        if (static_cast<std::size_t>(match.pageIndex) >= pages.size()) { return; }

        auto const& rawBounds = session->m_pageBounds[match.pageIndex];
        const urpdf::PdfPageBounds pageBounds{ rawBounds.x0, rawBounds.y0, rawBounds.x1, rawBounds.y1 };
        const auto matchBounds = urpdf::TrySearchMatchBounds(match.rects, pageBounds);
        if (!matchBounds) { return; }

        const auto offsets = urpdf::CalculateSearchMatchScrollOffsets(
            *matchBounds, pageBounds, pages[match.pageIndex], viewport, session->m_viewState.rotation);
        if (!offsets) { return; }

        if (m_host.notifyNavigation) { m_host.notifyNavigation(); }
        m_host.pdfScrollViewer.ChangeView(offsets->x, offsets->y, nullptr);
    }

    void DocumentSearchController::NavigateToNextSearchMatch(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (IsClosed() || !session || session->m_search.MatchCount() == 0) { return; }
        const std::optional<int32_t> previousPage = session->m_search.ActiveMatch()
            ? std::optional<int32_t>{ session->m_search.ActiveMatch()->pageIndex }
            : std::nullopt;
        if (!session->m_search.NextMatch()) { return; }
        auto const* active = session->m_search.ActiveMatch();
        if (!active) { return; }
        if (m_host.overlayController)
        {
            if (previousPage && *previousPage != active->pageIndex)
            {
                m_host.overlayController->RefreshSearchHighlights(session, *previousPage);
            }
            m_host.overlayController->RefreshSearchHighlights(session, active->pageIndex);
        }
        ScrollToSearchMatch(session, *active);
        UpdateSearchBarStatus(session);
    }

    void DocumentSearchController::NavigateToPreviousSearchMatch(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (IsClosed() || !session || session->m_search.MatchCount() == 0) { return; }
        const std::optional<int32_t> previousPage = session->m_search.ActiveMatch()
            ? std::optional<int32_t>{ session->m_search.ActiveMatch()->pageIndex }
            : std::nullopt;
        if (!session->m_search.PreviousMatch()) { return; }
        auto const* active = session->m_search.ActiveMatch();
        if (!active) { return; }
        if (m_host.overlayController)
        {
            if (previousPage && *previousPage != active->pageIndex)
            {
                m_host.overlayController->RefreshSearchHighlights(session, *previousPage);
            }
            m_host.overlayController->RefreshSearchHighlights(session, active->pageIndex);
        }
        ScrollToSearchMatch(session, *active);
        UpdateSearchBarStatus(session);
    }

    void DocumentSearchController::UpdateSearchBarStatus(std::shared_ptr<PdfDocumentSession> const& session)
    {
        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (IsClosed() || !session || session != activeSession) { return; }

        const auto state = session->m_search.State();
        const std::size_t total = session->m_search.MatchCount();
        const auto active = session->m_search.ActiveMatchIndex();
        const bool isSearching = state == urpdf::SearchStatus::searching;

        m_host.searchProgressRing.IsActive(isSearching);
        m_host.searchProgressRing.Visibility(isSearching ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);

        std::wstring statusText;
        if (total > 0)
        {
            if (active)
            {
                statusText = std::to_wstring(*active + 1) + L" of " + std::to_wstring(total);
            }
            else
            {
                statusText = std::to_wstring(total);
            }
        }
        else if (isSearching)
        {
            statusText = L"Searching...";
        }
        else if (state == urpdf::SearchStatus::ready)
        {
            statusText = L"No results";
        }
        else if (state == urpdf::SearchStatus::failed)
        {
            statusText = L"Search failed";
        }

        m_host.searchStatusText.Text(statusText);
        const bool canNavigate = total > 0;
        m_host.searchPreviousButton.IsEnabled(canNavigate);
        m_host.searchNextButton.IsEnabled(canNavigate);
    }

    bool DocumentSearchController::IsFocusInsideSearchBar() const
    {
        if (IsClosed() || !m_host.searchBar) { return false; }
        return IsFocusInsideElement(m_host.searchBar.XamlRoot(), m_host.searchBar);
    }

    bool DocumentSearchController::CanUseDocumentSearch()
    {
        if (IsClosed()
            || (m_host.printOverlay && m_host.printOverlay.Visibility() == xaml::Visibility::Visible)
            || m_host.settingsOverlay.Visibility() == xaml::Visibility::Visible
            || m_host.rootFrame.Content() != nullptr)
        {
            return false;
        }
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        return session && session->m_layoutLoaded;
    }

    void DocumentSearchController::SyncSearchBarToDocument(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (IsClosed()) { return; }

        if (!session || !session->m_layoutLoaded)
        {
            m_host.searchButton.IsEnabled(false);
            m_host.searchBar.Visibility(xaml::Visibility::Collapsed);
            m_isSyncingSearchText = true;
            m_host.searchTextBox.Text(L"");
            m_isSyncingSearchText = false;
            m_host.searchProgressRing.IsActive(false);
            m_host.searchProgressRing.Visibility(xaml::Visibility::Collapsed);
            m_host.searchStatusText.Text(L"");
            m_host.searchPreviousButton.IsEnabled(false);
            m_host.searchNextButton.IsEnabled(false);
            return;
        }

        m_host.searchButton.IsEnabled(true);
        m_host.searchBar.Visibility(session->m_searchBarOpen ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);

        std::wstring const& queryText = !session->m_searchDraftQuery.empty()
            ? session->m_searchDraftQuery
            : session->m_search.Query();
        if (std::wstring_view{ m_host.searchTextBox.Text() } != queryText)
        {
            m_isSyncingSearchText = true;
            m_host.searchTextBox.Text(queryText);
            m_isSyncingSearchText = false;
        }

        if (session->m_searchBarOpen
            && session->m_search.State() == urpdf::SearchStatus::idle
            && !urpdf::IsBlankSearchQuery(queryText))
        {
            StartDocumentSearch(session, queryText);
            return;
        }

        UpdateSearchBarStatus(session);
    }

    void DocumentSearchController::OpenSearchBar()
    {
        if (!CanUseDocumentSearch()) { return; }
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session) { return; }

        session->m_searchBarOpen = true;
        SyncSearchBarToDocument(session);
        if (m_host.searchTextBox.Focus(xaml::FocusState::Programmatic))
        {
            m_host.searchTextBox.SelectAll();
        }
        else if (m_host.dispatcher)
        {
            std::weak_ptr<bool> weakAlive = m_alive;
            m_host.dispatcher.TryEnqueue([this, weakAlive]()
            {
                if (!weakAlive.expired() && !IsClosed()
                    && m_host.searchBar.Visibility() == xaml::Visibility::Visible)
                {
                    m_host.searchTextBox.Focus(xaml::FocusState::Programmatic);
                    m_host.searchTextBox.SelectAll();
                }
            });
        }
    }

    void DocumentSearchController::CloseSearchBar()
    {
        if (IsClosed()) { return; }
        if (auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr)
        {
            CloseDocumentSearch(session);
        }
        m_host.searchBar.Visibility(xaml::Visibility::Collapsed);
        m_isSyncingSearchText = true;
        m_host.searchTextBox.Text(L"");
        m_isSyncingSearchText = false;
        m_host.searchProgressRing.IsActive(false);
        m_host.searchProgressRing.Visibility(xaml::Visibility::Collapsed);
        m_host.searchStatusText.Text(L"");
        m_host.searchPreviousButton.IsEnabled(false);
        m_host.searchNextButton.IsEnabled(false);
        m_host.pdfScrollViewer.Focus(xaml::FocusState::Programmatic);
    }

    void DocumentSearchController::SearchFor(std::wstring_view query)
    {
        if (!CanUseDocumentSearch() || urpdf::IsBlankSearchQuery(query)) { return; }
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session) { return; }

        session->m_searchDraftQuery.assign(query);
        OpenSearchBar();
        TriggerImmediateDocumentSearch(session, query);
    }

    void DocumentSearchController::HandleSearchButtonClick()
    {
        OpenSearchBar();
    }

    void DocumentSearchController::HandleFindInDocumentAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (!CanUseDocumentSearch()) { return; }
        OpenSearchBar();
        args.Handled(true);
    }

    void DocumentSearchController::HandleFindNextAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (!CanUseDocumentSearch()) { return; }
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session || !session->m_searchBarOpen) { return; }

        std::wstring query{ m_host.searchTextBox.Text() };
        TriggerImmediateDocumentSearch(session, query);
        args.Handled(true);
    }

    void DocumentSearchController::HandleFindPreviousAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (!CanUseDocumentSearch()) { return; }
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session || !session->m_searchBarOpen) { return; }

        std::wstring query{ m_host.searchTextBox.Text() };
        const auto state = session->m_search.State();
        if (session->m_search.Query() == query
            && (state == urpdf::SearchStatus::ready
                || (state == urpdf::SearchStatus::searching && session->m_search.MatchCount() > 0)))
        {
            NavigateToPreviousSearchMatch(session);
        }
        else
        {
            TriggerImmediateDocumentSearch(session, query);
        }
        args.Handled(true);
    }

    void DocumentSearchController::HandleSearchTextChanged()
    {
        if (IsClosed() || m_isSyncingSearchText) { return; }
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session || !session->m_searchBarOpen) { return; }

        std::wstring query{ m_host.searchTextBox.Text() };
        ScheduleDocumentSearch(session, std::move(query));
    }

    void DocumentSearchController::HandleSearchTextBoxKeyDown(xaml::Input::KeyRoutedEventArgs const& args)
    {
        if (IsClosed() || args.Key() != winrt::Windows::System::VirtualKey::Enter) { return; }
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session || !session->m_searchBarOpen) { return; }

        const auto shiftState = winrt::Microsoft::UI::Input::InputKeyboardSource::GetKeyStateForCurrentThread(
            winrt::Windows::System::VirtualKey::Shift);
        const bool shiftPressed = (shiftState & winrt::Windows::UI::Core::CoreVirtualKeyStates::Down)
            == winrt::Windows::UI::Core::CoreVirtualKeyStates::Down;

        std::wstring query{ m_host.searchTextBox.Text() };
        const auto state = session->m_search.State();
        if (shiftPressed && session->m_search.Query() == query
            && (state == urpdf::SearchStatus::ready
                || (state == urpdf::SearchStatus::searching && session->m_search.MatchCount() > 0)))
        {
            NavigateToPreviousSearchMatch(session);
        }
        else
        {
            TriggerImmediateDocumentSearch(session, query);
        }
        args.Handled(true);
    }

    void DocumentSearchController::HandleSearchPreviousButtonClick()
    {
        if (auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr)
        {
            NavigateToPreviousSearchMatch(session);
        }
    }

    void DocumentSearchController::HandleSearchNextButtonClick()
    {
        if (auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr)
        {
            NavigateToNextSearchMatch(session);
        }
    }

    void DocumentSearchController::HandleSearchCloseButtonClick()
    {
        CloseSearchBar();
    }
}
