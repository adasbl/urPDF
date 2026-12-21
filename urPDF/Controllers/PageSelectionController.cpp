#include "pch.h"

// Corresponding
#include "Controllers/PageSelectionController.h"

// Project
#include "Controllers/DocumentSearchController.h"
#include "Controllers/PageImageExporter.h"
#include "Controllers/WindowFullscreenController.h"
#include "Core/BackgroundWork.h"
#include "LinkHitArea.h"
#include "Pdf/MuPdfDocument.h"
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PageOverlayController.h"
#include "Rendering/PageOverlayRenderer.h"
#include "TextSelectionLayer.h"

// Standard C++
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <tuple>
#include <vector>

// Windows SDK / WinRT
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace media = winrt::Microsoft::UI::Xaml::Media;

namespace
{
    bool NeedsPageText(urpdf::PageTextSlot const& slot) noexcept
    {
        const auto state = slot.State();
        return state == urpdf::PageTextState::notLoaded || state == urpdf::PageTextState::loading;
    }

    struct PageTextResult
    {
        urpdf::PageText text;
        bool loaded{ false };
    };

    void SetClipboardText(winrt::hstring const& text, wchar_t const* failureMessage)
    {
        try
        {
            using namespace winrt::Windows::ApplicationModel::DataTransfer;
            DataPackage data;
            data.SetText(text);
            Clipboard::SetContent(data);
        }
        catch (...)
        {
            OutputDebugStringW(failureMessage);
        }
    }
}

namespace winrt::urPDF::implementation
{
    PageSelectionController::PageSelectionController(Host host)
        : m_host(std::move(host))
    {
        if (m_host.dispatcher)
        {
            std::weak_ptr<bool> weakAlive = m_alive;
            m_pageTextScrollTimer = m_host.dispatcher.CreateTimer();
            m_pageTextScrollTimer.Interval(std::chrono::milliseconds(20));
            m_pageTextScrollTimer.IsRepeating(true);
            m_pageTextScrollTimer.Tick([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired())
                {
                    ScrollPageTextDragAtEdge();
                }
            });
        }
    }

    PageSelectionController::~PageSelectionController()
    {
        Shutdown();
    }

    bool PageSelectionController::IsClosed() const
    {
        return !m_alive || (m_host.isClosed && m_host.isClosed());
    }

    void PageSelectionController::Shutdown() noexcept
    {
        if (!m_alive) { return; }
        m_alive.reset();
        if (m_pageTextScrollTimer)
        {
            try { m_pageTextScrollTimer.Stop(); } catch (...) {}
            m_pageTextScrollTimer = nullptr;
        }
        m_pageTextDrag.reset();
        m_lastPageTextClick.reset();
        m_pageTextLoadQueue.clear();
        m_pendingSelectionCopy.reset();
        m_pendingPageTextCopy.reset();
        m_contextMenuTarget = {};
        m_host.overlayController = nullptr;
        m_host.imageExporter = nullptr;
        m_host.searchController = nullptr;
        m_host.fullscreenController = nullptr;
        m_host.runtime.reset();
        m_host.workCancelled.reset();
    }

    void PageSelectionController::SetAllowSelectingImages(bool allow)
    {
        m_allowSelectingImages = allow;
        if (!m_allowSelectingImages && m_host.imageExporter && m_host.imageExporter->HasContextMenuTarget() && m_host.documentContextMenu)
        {
            m_host.documentContextMenu.Hide();
        }
    }

    bool PageSelectionController::IsDragging() const noexcept
    {
        return m_pageTextDrag.has_value();
    }

    void PageSelectionController::ClearLastPageTextClick() noexcept
    {
        m_lastPageTextClick.reset();
    }

    void PageSelectionController::HandleOverlaysClearing(std::uint64_t documentId)
    {
        if (m_lastPageTextClick)
        {
            const auto session = m_lastPageTextClick->session.lock();
            if (!session || documentId == 0 || session->m_documentId == documentId)
            {
                m_lastPageTextClick.reset();
            }
        }
        if (m_pageTextDrag)
        {
            auto session = m_pageTextDrag->press.session.lock();
            if (documentId == 0 || (session && session->m_documentId == documentId))
            {
                EndPageTextDrag();
            }
        }
    }

    void PageSelectionController::HandleWindowDeactivated()
    {
        m_lastPageTextClick.reset();
        if (m_pageTextDrag) { EndPageTextDrag(); }
    }

    void PageSelectionController::HandleScrollViewerUnloaded()
    {
        if (m_pageTextDrag) { EndPageTextDrag(); }
    }

    void PageSelectionController::HandleViewChanged()
    {
        if (m_pageTextDrag && m_pageTextDrag->moved)
        {
            UpdatePageTextDrag(m_pageTextDrag->position);
        }
    }

    void PageSelectionController::EnsurePageText(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex, bool prioritize)
    {
        if (IsClosed() || !m_host.workCancelled || m_host.workCancelled->load(std::memory_order_acquire)
            || !m_host.runtime || pageIndex < 0 || static_cast<std::size_t>(pageIndex) >= session->m_pageText.size())
        {
            return;
        }
        auto& slot = session->m_pageText[pageIndex];
        if (slot.State() != urpdf::PageTextState::notLoaded) { return; }
        if (m_isPageTextLoadRunning)
        {
            auto queued = std::find_if(m_pageTextLoadQueue.begin(), m_pageTextLoadQueue.end(),
                [&](auto const& item) { return item.second == pageIndex && item.first.lock() == session; });
            if (queued != m_pageTextLoadQueue.end())
            {
                if (!prioritize) { return; }
                m_pageTextLoadQueue.erase(queued);
            }
            if (prioritize) { m_pageTextLoadQueue.emplace_front(session, pageIndex); }
            else { m_pageTextLoadQueue.emplace_back(session, pageIndex); }
            return;
        }
        auto registration = m_host.runtime->Work().TryRegister();
        if (!registration) { return; }
        const auto requestId = *slot.BeginLoad();
        m_isPageTextLoadRunning = true;
        const auto generation = session->m_renderGeneration.load(std::memory_order_acquire);
        const auto documentId = session->m_documentId;
        const auto weakSession = std::weak_ptr<PdfDocumentSession>(session);
        std::weak_ptr<bool> weakAlive = m_alive;
        try
        {
            auto context = m_host.runtime->CloneContext();
            auto cancelled = m_host.workCancelled;
            auto dispatcher = m_host.dispatcher;
            QueueMuPdfWork(std::move(registration),
                [session, context = std::move(context), cancelled, generation, pageIndex]() mutable
                {
                    PageTextResult result;
                    if (cancelled->load(std::memory_order_acquire)) { return result; }
                    urpdf::RunDocumentOperation(session->m_documentMutex, session->m_renderGeneration, generation, [&]
                        {
                            if (cancelled->load(std::memory_order_acquire)) { return; }
                            result.text = urpdf::LoadPageText(context.get(), session->m_doc, pageIndex);
                            result.loaded = true;
                        });
                    return result;
                },
                [this, weakAlive, weakSession, cancelled, dispatcher, documentId, pageIndex, requestId]
                (std::optional<PageTextResult> result, std::exception_ptr error)
                {
                    PageTextResult completed;
                    if (result) { completed = std::move(*result); }
                    TryPublishResult(dispatcher, cancelled,
                        [this, weakAlive, weakSession, cancelled, documentId, pageIndex, requestId, completed = std::move(completed), error]() mutable
                        {
                            if (weakAlive.expired() || cancelled->load(std::memory_order_acquire)) { return; }
                            CompletePageTextLoad(weakSession, documentId, pageIndex, requestId,
                                std::move(completed.text), completed.loaded, error);
                        });
                });
        }
        catch (...)
        {
            CompletePageTextLoad(weakSession, documentId, pageIndex, requestId, {}, false, std::current_exception());
        }
    }

    void PageSelectionController::StartNextPageTextLoad()
    {
        while (!IsClosed() && !m_isPageTextLoadRunning && !m_pageTextLoadQueue.empty())
        {
            auto [weakSession, pageIndex] = m_pageTextLoadQueue.front();
            m_pageTextLoadQueue.pop_front();
            auto session = weakSession.lock();
            if (session && m_host.ownsDocument && m_host.ownsDocument(session, session->m_documentId))
            {
                EnsurePageText(session, pageIndex);
            }
        }
    }

    void PageSelectionController::CompletePageTextLoad(std::weak_ptr<PdfDocumentSession> const& weakSession, std::uint64_t documentId,
        int32_t pageIndex, std::uint64_t requestId, urpdf::PageText text, bool loaded, std::exception_ptr error)
    {
        m_isPageTextLoadRunning = false;
        if (IsClosed()) { return; }
        try
        {
            auto session = weakSession.lock();
            const bool belongsToWindow = session && m_host.ownsDocument && m_host.ownsDocument(session, documentId);
            if (belongsToWindow && pageIndex >= 0 && static_cast<std::size_t>(pageIndex) < session->m_pageText.size()
                && session->m_pageText[pageIndex].Complete(requestId, std::move(text), loaded, error != nullptr))
            {
                const auto state = session->m_pageText[pageIndex].State();
                auto const& word = session->m_wordSelectionPoints;
                const bool wordEndpoint = word && (word->anchor.page == pageIndex || word->focus.page == pageIndex);
                if (state == urpdf::PageTextState::ready || state == urpdf::PageTextState::failed)
                {
                    if (wordEndpoint) { UpdateWordTextSelection(session); }
                    else { ResolvePendingTextPositions(session, pageIndex); }
                    ResolvePendingImageClick(session, pageIndex);
                    if (m_host.overlayController)
                    {
                        m_host.overlayController->RefreshTextSelection(session, pageIndex);
                        m_host.overlayController->RefreshImageSelection(session, pageIndex);
                    }
                }
                else if ((session->m_pendingTextAnchor && session->m_pendingTextAnchor->page == pageIndex)
                    || (session->m_pendingTextFocus && session->m_pendingTextFocus->page == pageIndex)
                    || (session->m_pendingImageClick && session->m_pendingImageClick->page == pageIndex)
                    || wordEndpoint)
                {
                    // The render generation changed before a newly requested caret load ran.
                    EnsurePageText(session, pageIndex, true);
                }
            }
        }
        catch (...)
        {
#ifdef _DEBUG
            OutputDebugStringW(L"urPDF: page text completion could not be applied.\n");
#endif
        }
        try { StartNextPageTextLoad(); } catch (...) {}
        if (m_pendingPageTextCopy && m_pendingPageTextCopy->page == pageIndex) { ContinuePageTextCopy(); }
        if (m_pendingSelectionCopy && m_host.dispatcher)
        {
            // Starting a load can fail synchronously. Resume on the dispatcher so
            // a run of failed pages cannot recurse through load completion.
            std::weak_ptr<bool> weakAlive = m_alive;
            m_host.dispatcher.TryEnqueue([this, weakAlive]
            {
                if (!weakAlive.expired()) { ContinueSelectionCopy(); }
            });
        }
    }

    void PageSelectionController::ResolvePendingTextPositions(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
    {
        if (!session->m_textSelection) { return; }
        auto selection = *session->m_textSelection;
        auto const& slot = session->m_pageText[pageIndex];
        const auto resolve = [&](std::optional<urpdf::PendingTextPosition>& pending, urpdf::TextPosition& endpoint)
        {
            if (!pending || pending->page != pageIndex) { return; }
            if (slot.State() == urpdf::PageTextState::ready) { endpoint.caret = urpdf::HitTest(slot.Text(), pending->point); }
            pending.reset();
        };
        resolve(session->m_pendingTextAnchor, selection.anchor);
        resolve(session->m_pendingTextFocus, selection.focus);
        SetPageTextSelection(session, selection);
    }

    void PageSelectionController::UpdateWordTextSelection(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session->m_wordSelectionPoints) { return; }
        const auto [anchor, focus] = *session->m_wordSelectionPoints;
        auto const& anchorSlot = session->m_pageText[anchor.page];
        if (NeedsPageText(anchorSlot))
        {
            EnsurePageText(session, anchor.page, true);
            return;
        }

        auto const& anchorText = anchorSlot.Text();
        const auto word = urpdf::WordAt(anchorText, anchor.point);
        const auto anchorCaret = word ? word->first : urpdf::HitTest(anchorText, anchor.point);
        const urpdf::TextSelection anchorWord{ { anchor.page, anchorCaret }, { anchor.page, word ? word->second : anchorCaret } };

        auto const& focusSlot = session->m_pageText[focus.page];
        const bool focusPending = NeedsPageText(focusSlot);
        urpdf::TextCaretRange focusRange;
        if (word && !focusPending) { focusRange = urpdf::WordDragCarets(focusSlot.Text(), focus.point); }
        else
        {
            const auto caret = focusPending ? (focus.page < anchor.page ? 0u : urpdf::kPageEnd)
                : urpdf::HitTest(focusSlot.Text(), focus.point);
            focusRange = { caret, caret };
        }
        const auto selection = urpdf::ExtendWordSelection(anchorWord, focus.page, focusRange);
        const bool dragging = m_pageTextDrag && m_pageTextDrag->byWord && m_pageTextDrag->press.session.lock() == session;
        if (!dragging && !focusPending) { session->m_wordSelectionPoints.reset(); }
        SetPageTextSelection(session, selection.anchor != selection.focus ? std::optional{ selection } : std::nullopt);
        if (focusPending)
        {
            EnsurePageText(session, focus.page, true);
        }
    }

    void PageSelectionController::SetPageTextSelection(std::shared_ptr<PdfDocumentSession> const& session, std::optional<urpdf::TextSelection> selection)
    {
        if (session->m_textSelection == selection) { return; }
        const auto previous = std::exchange(session->m_textSelection, selection);
        if (!m_host.overlayController) { return; }
        std::vector<int32_t> changedPages;
        for (auto const& [element, entry] : m_host.overlayController->Overlays())
        {
            const auto binding = entry->state.CurrentBinding();
            if (!binding || entry->session.lock() != session) { continue; }
            const auto page = binding->pageIndex;
            const auto before = previous ? urpdf::PageSelectionCarets(*previous, page) : std::nullopt;
            const auto after = selection ? urpdf::PageSelectionCarets(*selection, page) : std::nullopt;
            if (before != after) { changedPages.push_back(page); }
        }
        for (auto page : changedPages)
        {
            m_host.overlayController->RefreshTextSelection(session, page);
            if (selection && urpdf::PageSelectionCarets(*selection, page)) { EnsurePageText(session, page); }
        }
    }

    void PageSelectionController::CancelSelectionCopy(std::shared_ptr<PdfDocumentSession> const& session) noexcept
    {
        if (m_pendingSelectionCopy && m_pendingSelectionCopy->session.lock() == session) { m_pendingSelectionCopy.reset(); }
    }

    void PageSelectionController::ClearPageTextSelection(std::shared_ptr<PdfDocumentSession> const& session)
    {
        CancelSelectionCopy(session);
        if (m_lastPageTextClick && m_lastPageTextClick->session.lock() == session) { m_lastPageTextClick.reset(); }
        session->m_pendingTextAnchor.reset();
        session->m_pendingTextFocus.reset();
        session->m_wordSelectionPoints.reset();
        SetPageTextSelection(session, std::nullopt);
        if (m_pageTextDrag && m_pageTextDrag->press.session.lock() == session) { EndPageTextDrag(); }
    }

    void PageSelectionController::SetSelectedPageImage(std::shared_ptr<PdfDocumentSession> const& session,
        std::optional<urpdf::PageImageSelection> selection)
    {
        if (selection)
        {
            session->m_pendingImageClick.reset();
            ClearPageTextSelection(session);
        }
        if (session->m_selectedImage == selection) { return; }
        const auto previous = std::exchange(session->m_selectedImage, selection);
        if (previous && m_host.overlayController) { m_host.overlayController->RefreshImageSelection(session, previous->page); }
        if (selection && (!previous || previous->page != selection->page))
        {
            if (m_host.overlayController) { m_host.overlayController->RefreshImageSelection(session, selection->page); }
            EnsurePageText(session, selection->page);
        }
    }

    void PageSelectionController::ClearPageImageSelection(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (m_host.imageExporter) { m_host.imageExporter->ClearContextMenuTarget(session); }
        session->m_pendingImageClick.reset();
        SetSelectedPageImage(session, std::nullopt);
    }

    void PageSelectionController::SelectPageWordOrImage(std::shared_ptr<PdfDocumentSession> const& session, urpdf::PendingTextPosition target)
    {
        session->m_wordSelectionPoints = urpdf::WordSelectionPoints{ target, target };
        if (m_allowSelectingImages)
        {
            session->m_pendingImageClick = target;
            if (!NeedsPageText(session->m_pageText[target.page]))
            {
                ResolvePendingImageClick(session, target.page);
            }
        }
        UpdateWordTextSelection(session);
    }

    void PageSelectionController::ResolvePendingImageClick(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
    {
        if (!session->m_pendingImageClick || session->m_pendingImageClick->page != pageIndex) { return; }
        const auto pending = std::exchange(session->m_pendingImageClick, std::nullopt);
        auto const& slot = session->m_pageText[pageIndex];
        if (slot.State() != urpdf::PageTextState::ready || urpdf::IsOverText(slot.Text(), pending->point))
        {
            SetSelectedPageImage(session, std::nullopt);
            return;
        }
        if (const auto imageIndex = urpdf::HitTestImage(slot.Text().images, pending->point))
        {
            SetSelectedPageImage(session, urpdf::PageImageSelection{ pageIndex, *imageIndex });
        }
        else
        {
            SetSelectedPageImage(session, std::nullopt);
        }
    }

    void PageSelectionController::SelectAll()
    {
        const auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session || session->m_pagecount <= 0) { return; }

        const urpdf::TextSelection all{ { 0, 0 }, { session->m_pagecount - 1, urpdf::kPageEnd } };
        if (session->m_textSelection == all && !session->m_pendingTextAnchor && !session->m_pendingTextFocus
            && !session->m_wordSelectionPoints && !m_pageTextDrag) { return; }

        ClearPageImageSelection(session);
        ClearPageTextSelection(session);
        // The sentinel does not require loading the last page. The same overlay path
        // used for dragging loads text only for realized pages until a copy is requested.
        SetPageTextSelection(session, all);
    }

    bool PageSelectionController::HasSelection()
    {
        const auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        return session && session->m_textSelection
            && session->m_textSelection->anchor != session->m_textSelection->focus;
    }

    bool PageSelectionController::HasImageSelection()
    {
        const auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        return session && session->m_selectedImage.has_value();
    }

    bool PageSelectionController::CopySelectionText()
    {
        const auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session || !m_host.dispatcher) { return false; }

        auto const& selection = session->m_textSelection;
        auto const& word = session->m_wordSelectionPoints;
        const bool pendingDrag = session->m_pendingTextFocus && session->m_pendingTextFocus != session->m_pendingTextAnchor;
        if (!word && (!selection || (selection->anchor == selection->focus && !pendingDrag))) { return false; }

        const auto firstPage = word ? (std::min)(word->anchor.page, word->focus.page) : selection->InDocumentOrder().first.page;
        const auto clipboardSequence = GetClipboardSequenceNumber();
        std::weak_ptr<bool> weakAlive = m_alive;
        if (!m_host.dispatcher.TryEnqueue([this, weakAlive]
            {
                if (!weakAlive.expired()) { ContinueSelectionCopy(); }
            })) { return false; }

        m_pendingSelectionCopy = PendingSelectionCopy{ session, firstPage, clipboardSequence };
        return true;
    }

    bool PageSelectionController::CopySelectedImage()
    {
        const auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session || !session->m_selectedImage || !m_host.imageExporter) { return false; }
        return m_host.imageExporter->QueueImageCopy(session, *session->m_selectedImage);
    }

    urpdf::DocumentContextMenuItems PageSelectionController::ApplyDocumentContextMenuItems(urpdf::DocumentContextMenuItems items) const
    {
        auto const& parts = m_host.documentContextMenuParts;
        const auto show = [](xaml::UIElement const& element, bool visible)
            {
                if (element) { element.Visibility(visible ? xaml::Visibility::Visible : xaml::Visibility::Collapsed); }
            };
        const auto apply = [&](xaml::UIElement const& element, bool& visible)
            {
                visible = visible && element;
                show(element, visible);
            };
        apply(parts.copyImage, items.copyImage);
        apply(parts.saveImageAs, items.saveImageAs);
        apply(parts.openLink, items.openLink);
        apply(parts.copyLinkAddress, items.copyLinkAddress);
        apply(parts.goToPage, items.goToPage);
        apply(parts.copy, items.copy);
        apply(parts.findSelection, items.findSelection);
        apply(parts.selectAll, items.selectAll);
        apply(parts.copyPageText, items.copyPageText);
        apply(parts.copyPageAsImage, items.copyPageAsImage);
        apply(parts.savePageAsImage, items.savePageAsImage);
        apply(parts.findInDocument, items.findInDocument);
        apply(parts.zoom, items.zoom);
        apply(parts.rotate, items.rotate);
        apply(parts.bookView, items.bookView);
        apply(parts.print, items.print);
        apply(parts.showInFileExplorer, items.showInFileExplorer);
        apply(parts.copyFilePath, items.copyFilePath);

        using Section = urpdf::DocumentContextMenuSection;
        show(parts.linkSeparator, items.HasSeparatorBefore(Section::link));
        show(parts.textSeparator, items.HasSeparatorBefore(Section::text));
        show(parts.pageSeparator, items.HasSeparatorBefore(Section::page));
        show(parts.viewSeparator, items.HasSeparatorBefore(Section::view));
        show(parts.fileSeparator, items.HasSeparatorBefore(Section::file));
        return items;
    }

    void PageSelectionController::HandleScrollViewerContextRequested(xaml::Input::ContextRequestedEventArgs const& args)
    {
        if (IsClosed() || !m_host.documentContextMenu) { return; }
        const auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        const auto presented = m_host.presentedSession ? m_host.presentedSession() : nullptr;
        if (!session || presented != session) { return; }

        auto source = args.OriginalSource().try_as<xaml::DependencyObject>();
        while (source && source != m_host.pdfScrollViewer)
        {
            if (source.try_as<controls::Primitives::ScrollBar>()) { return; }
            source = media::VisualTreeHelper::GetParent(source);
        }

        const bool allowImages = m_allowSelectingImages && m_host.imageExporter;
        urpdf::DocumentContextMenuContext context;
        context.pageCount = session->m_pagecount;
        context.hasFilePath = !session->m_documentPath.empty();

        std::optional<urpdf::PageImageSelection> targetImage;
        foundation::Point showPosition{};
        const bool fromPointer = args.TryGetPosition(m_host.pdfScrollViewer, showPosition);
        bool hasPosition = fromPointer;
        if (fromPointer)
        {
            if (const auto target = PageTextPositionAtPointer(session, showPosition, true))
            {
                if (target->page >= 0 && static_cast<std::size_t>(target->page) < session->m_pageText.size())
                {
                    context.page = target->page;
                    if (static_cast<std::size_t>(target->page) < session->m_pageLinks.size())
                    {
                        auto const& links = session->m_pageLinks[target->page];
                        if (links.State() == urpdf::PageLinksState::ready)
                        {
                            context.link = urpdf::HitTestLink(links.Links(), target->point);
                        }
                    }

                    auto const& slot = session->m_pageText[target->page];
                    if (slot.State() == urpdf::PageTextState::ready)
                    {
                        const auto imageIndex = allowImages ? urpdf::HitTestImage(slot.Text().images, target->point) : std::nullopt;
                        if (imageIndex)
                        {
                            targetImage = urpdf::PageImageSelection{ target->page, *imageIndex };
                            SetSelectedPageImage(session, targetImage);
                        }
                    }
                    else if (NeedsPageText(slot))
                    {
                        EnsurePageText(session, target->page, true);
                    }
                }
            }
        }
        else if (allowImages && session->m_selectedImage && m_host.overlayController)
        {
            targetImage = session->m_selectedImage;
            if (const auto element = m_host.pagesRepeater.TryGetElement(targetImage->page))
            {
                const auto* overlay = m_host.overlayController->TryGetOverlay(element);
                const auto parts = TryGetPageElementParts(element);
                if (overlay && parts && overlay->state.Mapping()
                    && targetImage->page >= 0
                    && static_cast<std::size_t>(targetImage->page) < session->m_pageText.size()
                    && session->m_pageText[targetImage->page].State() == urpdf::PageTextState::ready)
                {
                    if (const auto* image = urpdf::FindPageImage(
                        session->m_pageText[targetImage->page].Text().images, targetImage->imageIndex))
                    {
                        if (const auto rect = overlay->state.Mapping()->PdfToElementRect(image->bounds))
                        {
                            const foundation::Point center{
                                static_cast<float>(rect->x + rect->width / 2.0),
                                static_cast<float>(rect->y + rect->height / 2.0) };
                            showPosition = parts->selection.TransformToVisual(m_host.pdfScrollViewer).TransformPoint(center);
                            hasPosition = std::isfinite(showPosition.X) && std::isfinite(showPosition.Y);
                        }
                    }
                }
            }
        }

        if (!fromPointer)
        {
            // Keyboard invocations target the selected image, or else the current page.
            context.page = targetImage ? targetImage->page : session->m_currentPageIndex - 1;
        }
        context.hasImage = targetImage.has_value();
        // Selecting an image above clears the text selection.
        context.hasTextSelection = HasSelection();

        auto items = urpdf::DocumentContextMenuItemsFor(context);
        ContextMenuTarget target{ session, context.page, {}, {} };
        if (context.link) { target.link = *context.link; }
        if (items.goToPage)
        {
            if (const auto item = m_host.documentContextMenuParts.goToPage.try_as<controls::MenuFlyoutItem>())
            {
                item.Text(L"Go to page " + winrt::to_hstring(context.link->targetPageIndex + 1));
            }
        }
        if (items.findSelection)
        {
            // Unloaded pages leave the selection text empty, which hides the item.
            const auto selectionText = urpdf::SelectionText(session->m_pageText, *session->m_textSelection);
            const auto label = urpdf::FindSelectionMenuText(selectionText);
            items.findSelection = !label.empty();
            if (const auto item = m_host.documentContextMenuParts.findSelection.try_as<controls::MenuFlyoutItem>())
            {
                item.Text(label);
            }
            target.findQuery = urpdf::FindSelectionQuery(selectionText);
        }
        items = ApplyDocumentContextMenuItems(items);
        if (items.IsEmpty()) { return; }
        m_contextMenuTarget = std::move(target);

        if (m_host.imageExporter)
        {
            if (targetImage) { m_host.imageExporter->SetContextMenuTarget(session, *targetImage); }
            else { m_host.imageExporter->ClearContextMenuTarget(session); }
        }
        controls::Primitives::FlyoutShowOptions options;
        if (hasPosition) { options.Position(showPosition); }
        options.ShowMode(controls::Primitives::FlyoutShowMode::Standard);
        m_host.documentContextMenu.ShowAt(m_host.pdfScrollViewer, options);
        args.Handled(true);
    }

    void PageSelectionController::HandleCopyImageMenuItemClick()
    {
        if (m_host.imageExporter)
        {
            if (const auto target = m_host.imageExporter->TakeContextMenuTarget())
            {
                if (auto session = target->session.lock())
                {
                    m_host.imageExporter->QueueImageCopy(session, target->selection);
                    return;
                }
            }
        }
        CopySelectedImage();
    }

    std::shared_ptr<PdfDocumentSession> PageSelectionController::ContextMenuSession() const
    {
        auto session = m_contextMenuTarget.session.lock();
        const auto selected = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        return session && session == selected ? session : nullptr;
    }

    std::optional<int32_t> PageSelectionController::ContextMenuPage() const
    {
        const auto session = ContextMenuSession();
        const auto page = m_contextMenuTarget.page;
        if (!session || !page || *page < 0 || *page >= session->m_pagecount) { return std::nullopt; }
        return page;
    }

    void PageSelectionController::HandleContextMenuCopyClick()
    {
        if (!IsClosed() && ContextMenuSession()) { CopySelectionText(); }
    }

    void PageSelectionController::HandleContextMenuFindSelectionClick()
    {
        if (IsClosed() || !m_host.searchController || m_contextMenuTarget.findQuery.empty() || !ContextMenuSession()) { return; }
        m_host.searchController->SearchFor(m_contextMenuTarget.findQuery);
    }

    void PageSelectionController::HandleContextMenuSelectAllClick()
    {
        if (!IsClosed() && ContextMenuSession()) { SelectAll(); }
    }

    void PageSelectionController::HandleContextMenuOpenLinkClick()
    {
        auto const& link = m_contextMenuTarget.link;
        if (IsClosed() || !link || link->kind != urpdf::PageLinkKind::external || !ContextMenuSession()) { return; }
        LaunchExternalUriAsync(link->uri);
    }

    void PageSelectionController::HandleContextMenuCopyLinkAddressClick()
    {
        auto const& link = m_contextMenuTarget.link;
        if (IsClosed() || !link || link->kind != urpdf::PageLinkKind::external || link->uri.empty() || !ContextMenuSession()) { return; }
        SetClipboardText(winrt::to_hstring(link->uri), L"urPDF: could not copy the link address to the clipboard.\n");
    }

    void PageSelectionController::HandleContextMenuGoToPageClick()
    {
        auto const& link = m_contextMenuTarget.link;
        if (IsClosed() || !link || link->kind != urpdf::PageLinkKind::internal || !m_host.scrollToPage) { return; }
        const auto session = ContextMenuSession();
        if (!session || link->targetPageIndex < 0 || link->targetPageIndex >= session->m_pagecount) { return; }
        m_host.scrollToPage(link->targetPageIndex + 1);
    }

    void PageSelectionController::HandleContextMenuCopyPageTextClick()
    {
        const auto session = IsClosed() ? nullptr : ContextMenuSession();
        const auto page = m_contextMenuTarget.page;
        if (!session || !page || *page < 0 || static_cast<std::size_t>(*page) >= session->m_pageText.size()) { return; }

        m_pendingPageTextCopy = PendingPageTextCopy{ session, *page, GetClipboardSequenceNumber() };
        ContinuePageTextCopy();
    }

    void PageSelectionController::ContinuePageTextCopy()
    {
        if (IsClosed() || !m_pendingPageTextCopy) { return; }
        const auto pending = *m_pendingPageTextCopy;
        const auto session = pending.session.lock();
        if (!session || pending.clipboardSequence != GetClipboardSequenceNumber()
            || pending.page < 0 || static_cast<std::size_t>(pending.page) >= session->m_pageText.size())
        {
            m_pendingPageTextCopy.reset();
            return;
        }
        auto const& slot = session->m_pageText[pending.page];
        const auto text = urpdf::PageCopyText(slot);
        if (!text)
        {
            // A load discarded by a render generation change leaves the page unloaded.
            if (slot.State() == urpdf::PageTextState::notLoaded) { EnsurePageText(session, pending.page, true); }
            return;
        }
        m_pendingPageTextCopy.reset();
        if (!text->empty()) { SetClipboardText(winrt::hstring{ *text }, L"urPDF: could not copy page text to the clipboard.\n"); }
    }

    void PageSelectionController::HandleClearPdfSelectionAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (IsClosed()
            || (m_host.printOverlay && m_host.printOverlay.Visibility() == xaml::Visibility::Visible)
            || m_host.settingsOverlay.Visibility() == xaml::Visibility::Visible
            || m_host.rootFrame.Content() != nullptr)
        {
            return;
        }

        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session && m_host.presentedSession) { session = m_host.presentedSession(); }
        if (session)
        {
            const bool hasSelection = session->m_textSelection || session->m_wordSelectionPoints
                || session->m_selectedImage || session->m_pendingImageClick;

            if (session->m_searchBarOpen && m_host.searchController
                && (m_host.searchController->IsFocusInsideSearchBar() || !hasSelection))
            {
                m_host.searchController->CloseSearchBar();
                args.Handled(true);
                return;
            }

            if (hasSelection)
            {
                ClearPageTextSelection(session);
                ClearPageImageSelection(session);
                args.Handled(true);
                return;
            }
        }

        if (m_host.fullscreenController && m_host.fullscreenController->IsFullscreen())
        {
            m_host.fullscreenController->ExitFullscreen();
            args.Handled(true);
        }
    }

    void PageSelectionController::HandleScrollViewerTapped(xaml::Input::TappedRoutedEventArgs const& args)
    {
        // Page taps are handled by the selection layer. Taps on viewer chrome
        // such as scroll bars must not clear the current selection.
        auto source = args.OriginalSource().try_as<xaml::DependencyObject>();
        if (source == m_host.pagesRepeater) { return; }
        while (source && source != m_host.pdfScrollViewer)
        {
            if (source.try_as<winrt::urPDF::TextSelectionLayer>() || source.try_as<controls::Primitives::ScrollBar>()) { return; }
            source = media::VisualTreeHelper::GetParent(source);
        }
        m_lastPageTextClick.reset();
        if (auto session = m_host.presentedSession ? m_host.presentedSession() : nullptr)
        {
            ClearPageTextSelection(session);
            ClearPageImageSelection(session);
        }
    }

    bool PageSelectionController::IsTextInputFocused() const
    {
        const auto root = m_host.pdfScrollViewer.XamlRoot();
        if (!root) { return true; }
        auto focused = xaml::Input::FocusManager::GetFocusedElement(root).try_as<xaml::DependencyObject>();
        while (focused)
        {
            if (focused.try_as<controls::TextBox>() || focused.try_as<controls::RichEditBox>()
                || focused.try_as<controls::PasswordBox>() || focused.try_as<controls::NumberBox>()) { return true; }
            focused = media::VisualTreeHelper::GetParent(focused);
        }
        return false;
    }

    void PageSelectionController::HandleCopyPdfTextAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (IsClosed() || IsTextInputFocused()) { return; }
        if (CopySelectionText() || CopySelectedImage()) { args.Handled(true); }
    }

    void PageSelectionController::HandleSelectAllPdfTextAccelerator(xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
    {
        if (IsClosed() || IsTextInputFocused()
            || (m_host.printOverlay && m_host.printOverlay.Visibility() == xaml::Visibility::Visible)
            || m_host.settingsOverlay.Visibility() == xaml::Visibility::Visible
            || m_host.rootFrame.Content() != nullptr)
        {
            return;
        }
        const auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session || !session->m_layoutLoaded) { return; }
        SelectAll();
        args.Handled(true);
    }

    void PageSelectionController::ContinueSelectionCopy()
    {
        if (IsClosed() || !m_pendingSelectionCopy) { return; }
        auto session = m_pendingSelectionCopy->session.lock();
        if (!session || m_pendingSelectionCopy->clipboardSequence != GetClipboardSequenceNumber())
        {
            m_pendingSelectionCopy.reset();
            return;
        }
        auto const& word = session->m_wordSelectionPoints;
        if (word && (NeedsPageText(session->m_pageText[word->anchor.page]) || NeedsPageText(session->m_pageText[word->focus.page]))) { return; }
        if (!session->m_textSelection)
        {
            m_pendingSelectionCopy.reset();
            return;
        }
        try
        {
            const auto selection = *session->m_textSelection;
            const auto [begin, end] = selection.InDocumentOrder();
            if (begin.page < 0 || static_cast<std::size_t>(end.page) >= session->m_pageText.size())
            {
                m_pendingSelectionCopy.reset();
                return;
            }
            auto& nextPage = m_pendingSelectionCopy->nextPage;
            for (; nextPage <= end.page; ++nextPage)
            {
                const auto state = session->m_pageText[nextPage].State();
                if (state == urpdf::PageTextState::ready || state == urpdf::PageTextState::failed) { continue; }
                if (!urpdf::PageSelectionCarets(selection, nextPage)
                    && (!session->m_pendingTextAnchor || session->m_pendingTextAnchor->page != nextPage)
                    && (!session->m_pendingTextFocus || session->m_pendingTextFocus->page != nextPage)) { continue; }
                if (!m_isPageTextLoadRunning) { EnsurePageText(session, nextPage, true); }
                return;
            }
            const auto clipboardSequence = m_pendingSelectionCopy->clipboardSequence;
            m_pendingSelectionCopy.reset();
            const auto text = urpdf::SelectionText(session->m_pageText, selection);
            // While text was loading, the user may have copied from a text box or another app.
            if (text.empty() || clipboardSequence != GetClipboardSequenceNumber()) { return; }

            using namespace winrt::Windows::ApplicationModel::DataTransfer;
            DataPackage data;
            data.SetText(text);
            Clipboard::SetContent(data);
        }
        catch (...)
        {
            m_pendingSelectionCopy.reset();
            OutputDebugStringW(L"urPDF: could not copy PDF text to the clipboard.\n");
        }
    }

    void PageSelectionController::HandleTextSelectionLayerPointerEntered(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (IsClosed() || !m_host.overlayController) { return; }
        auto layer = sender.as<winrt::urPDF::TextSelectionLayer>();
        const auto* overlay = m_host.overlayController->TryGetOverlay(GetPageElementForTextSelectionLayer(layer));
        if (!overlay) { return; }
        const auto binding = overlay->state.CurrentBinding();
        auto session = overlay->session.lock();
        UpdatePageTextCursor(layer, overlay, args);
        if (session && binding) { EnsurePageText(session, binding->pageIndex); }
    }

    void PageSelectionController::HandleTextSelectionLayerPointerPressed(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (IsClosed() || m_pageTextDrag || !m_host.overlayController) { return; }
        const auto previous = std::exchange(m_lastPageTextClick, std::nullopt);
        // LinkHitArea is in the Canvas above this layer, so its presses never
        // route through the selection layer.
        auto layer = sender.as<winrt::urPDF::TextSelectionLayer>();
        auto element = GetPageElementForTextSelectionLayer(layer);
        const auto* overlay = m_host.overlayController->TryGetOverlay(element);
        if (!overlay) { return; }
        const auto binding = overlay->state.CurrentBinding();
        const auto& mapping = overlay->state.Mapping();
        auto session = overlay->session.lock();
        if (!mapping || !binding || !session || binding->pageIndex < 0
            || static_cast<std::size_t>(binding->pageIndex) >= session->m_pageText.size()) { return; }

        const auto point = args.GetCurrentPoint(layer);
        const auto position = point.Position();
        const urpdf::ElementPoint elementPoint{ position.X, position.Y };
        if (!point.Properties().IsLeftButtonPressed() || mapping->IsElementPointInsidePage(elementPoint) != true) { return; }
        using winrt::Microsoft::UI::Input::PointerDeviceType;
        using winrt::Microsoft::UI::Input::PointerUpdateKind;
        const auto pointer = args.Pointer();
        const auto device = pointer.PointerDeviceType();
        if (device == PointerDeviceType::Mouse && point.Properties().PointerUpdateKind() != PointerUpdateKind::LeftButtonPressed) { return; }
        const auto pdfPoint = mapping->ElementToPdfPoint(elementPoint);
        if (!pdfPoint) { return; }

        const auto pageIndex = binding->pageIndex;
        auto const& slot = session->m_pageText[pageIndex];
        const auto pressed = args.GetCurrentPoint(m_host.pdfScrollViewer).Position();
        const PageTextClick press{ session, pressed, point.Timestamp(), pageIndex };
        bool doubleClick = false;
        if (device == PointerDeviceType::Mouse && previous && previous->session.lock() == session
            && previous->page == pageIndex && press.timestamp >= previous->timestamp
            && press.timestamp - previous->timestamp <= static_cast<std::uint64_t>(GetDoubleClickTime()) * 1000)
        {
            const auto scale = m_host.getRasterizationScale ? m_host.getRasterizationScale() : 1.0;
            const auto dpi = static_cast<UINT>(std::lround(USER_DEFAULT_SCREEN_DPI * scale));
            const auto halfWidth = GetSystemMetricsForDpi(SM_CXDOUBLECLK, dpi) / (2.0 * scale);
            const auto halfHeight = GetSystemMetricsForDpi(SM_CYDOUBLECLK, dpi) / (2.0 * scale);
            doubleClick = std::abs(pressed.X - previous->position.X) <= halfWidth && std::abs(pressed.Y - previous->position.Y) <= halfHeight;
        }
        ClearPageImageSelection(session);
        ClearPageTextSelection(session);
        const bool directContact = device == PointerDeviceType::Touch || device == PointerDeviceType::Pen;
        // Keep capture as the layout recycles the page where the gesture began.
        const auto capture = m_host.pagesRepeater;
        if (!capture.CapturePointer(pointer)) { return; }
        m_pageTextDrag = PageTextDrag{ capture, directContact ? xaml::UIElement(layer) : nullptr,
            pointer, press, pressed, doubleClick };
        args.Handled(true);

        if (directContact)
        {
            // WinUI can register the contact after PointerPressed returns.
            // Restore system gestures when this selection ends.
            layer.ManipulationMode(xaml::Input::ManipulationModes::None);
            layer.CancelDirectManipulations();
        }
        m_host.pdfScrollViewer.Focus(xaml::FocusState::Pointer);
        if (!OwnsPageTextPointer(capture, args)) { return; }

        if (doubleClick)
        {
            SelectPageWordOrImage(session, { pageIndex, *pdfPoint });
            return;
        }

        const bool ready = slot.State() == urpdf::PageTextState::ready;
        const urpdf::TextPosition caret{ pageIndex, ready ? urpdf::HitTest(slot.Text(), *pdfPoint) : 0 };
        if (!ready && slot.State() != urpdf::PageTextState::failed)
        {
            session->m_pendingTextAnchor = urpdf::PendingTextPosition{ pageIndex, *pdfPoint };
            session->m_pendingTextFocus = session->m_pendingTextAnchor;
        }
        SetPageTextSelection(session, urpdf::TextSelection{ caret, caret });
        if (session->m_pendingTextAnchor) { EnsurePageText(session, pageIndex, true); }
    }

    bool PageSelectionController::OwnsPageTextPointer(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args) const
    {
        return m_pageTextDrag && m_pageTextDrag->capture == sender
            && m_pageTextDrag->pointer.PointerId() == args.Pointer().PointerId();
    }

    void PageSelectionController::HandleTextSelectionLayerPointerMoved(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (IsClosed() || !m_host.overlayController) { return; }
        const auto layer = sender.as<winrt::urPDF::TextSelectionLayer>();
        const auto* overlay = m_host.overlayController->TryGetOverlay(GetPageElementForTextSelectionLayer(layer));
        UpdatePageTextCursor(layer, overlay, args);
    }

    void PageSelectionController::HandlePageTextPointerMoved(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (IsClosed() || !OwnsPageTextPointer(sender, args)) { return; }
        UpdatePageTextDrag(args.GetCurrentPoint(m_host.pdfScrollViewer).Position());
        args.Handled(true);
    }

    void PageSelectionController::HandlePageTextPointerReleased(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (!OwnsPageTextPointer(sender, args)) { return; }
        const auto point = args.GetCurrentPoint(m_host.pdfScrollViewer);
        if (args.Pointer().PointerDeviceType() == winrt::Microsoft::UI::Input::PointerDeviceType::Mouse
            && point.Properties().IsLeftButtonPressed()) { return; }
        UpdatePageTextDrag(point.Position());
        if (m_pageTextDrag) { EndPageTextDrag(true); }
        args.Handled(true);
    }

    void PageSelectionController::HandlePageTextPointerCanceled(foundation::IInspectable const& sender, xaml::Input::PointerRoutedEventArgs const& args)
    {
        if (OwnsPageTextPointer(sender, args)) { EndPageTextDrag(); }
    }

    void PageSelectionController::HandlePageTextDoubleTapped(xaml::Input::DoubleTappedRoutedEventArgs const& args)
    {
        // Mouse double-clicks are recognized on the second press, before any drag.
        if (IsClosed() || args.PointerDeviceType() == winrt::Microsoft::UI::Input::PointerDeviceType::Mouse
            || (m_pageTextDrag && m_pageTextDrag->moved)) { return; }
        auto session = m_host.presentedSession ? m_host.presentedSession() : nullptr;
        if (!session) { return; }

        auto source = args.OriginalSource().try_as<xaml::DependencyObject>();
        const auto repeater = m_host.pagesRepeater;
        while (source && source != repeater)
        {
            if (source.try_as<winrt::urPDF::LinkHitArea>()) { return; }
            source = media::VisualTreeHelper::GetParent(source);
        }
        const auto target = PageTextPositionAtPointer(session, args.GetPosition(m_host.pdfScrollViewer), true);
        if (!target) { return; }

        ClearPageImageSelection(session);
        ClearPageTextSelection(session);
        SelectPageWordOrImage(session, *target);
        args.Handled(true);
    }

    std::optional<urpdf::PendingTextPosition> PageSelectionController::PageTextPositionAtPointer(
        std::shared_ptr<PdfDocumentSession> const& session, foundation::Point viewPosition, bool requireInsidePage)
    {
        if (!m_host.overlayController) { return std::nullopt; }
        const auto repeater = m_host.pagesRepeater;
        const auto scrollViewer = m_host.pdfScrollViewer;
        const auto width = static_cast<float>(scrollViewer.ViewportWidth());
        const auto height = static_cast<float>(scrollViewer.ViewportHeight());
        if (std::isfinite(width) && width > 0.0f) { viewPosition.X = std::clamp(viewPosition.X, 0.0f, width); }
        if (std::isfinite(height) && height > 0.0f) { viewPosition.Y = std::clamp(viewPosition.Y, 0.0f, height); }
        const auto position = scrollViewer.TransformToVisual(repeater).TransformPoint(viewPosition);
        if (!std::isfinite(position.X) || !std::isfinite(position.Y)) { return std::nullopt; }
        auto const& rects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout)->PageRects();
        const auto generation = session->m_renderGeneration.load(std::memory_order_acquire);
        xaml::UIElement nearestElement{ nullptr };
        PageOverlayElement const* nearestEntry = nullptr;
        std::tuple<float, float, int32_t> nearestScore;
        for (auto const& [element, entry] : m_host.overlayController->Overlays())
        {
            const auto binding = entry->state.CurrentBinding();
            if (!binding || binding->generation != generation || entry->session.lock() != session
                || !entry->state.Mapping() || binding->pageIndex < 0) { continue; }
            const auto page = static_cast<std::size_t>(binding->pageIndex);
            if (page >= rects.size() || page >= session->m_pageText.size()) { continue; }
            auto const& rect = rects[page];
            if (rect.Width <= 0 || rect.Height <= 0) { continue; }
            // Prefer a containing page, then the nearest row, then the closest column.
            const float dy = (std::max)({ 0.0f, rect.Y - position.Y, position.Y - (rect.Y + rect.Height) });
            const float dx = (std::max)({ 0.0f, rect.X - position.X, position.X - (rect.X + rect.Width) });
            const auto score = std::tuple{ dy, dx, binding->pageIndex };
            if (nearestEntry && score >= nearestScore) { continue; }
            nearestScore = score;
            nearestElement = element;
            nearestEntry = entry.get();
        }
        if (!nearestEntry) { return std::nullopt; }
        const auto parts = TryGetPageElementParts(nearestElement);
        if (!parts) { return std::nullopt; }
        const auto local = repeater.TransformToVisual(parts->selection).TransformPoint(position);
        const urpdf::ElementPoint elementPoint{ local.X, local.Y };
        auto const& mapping = *nearestEntry->state.Mapping();
        if (requireInsidePage && mapping.IsElementPointInsidePage(elementPoint) != true) { return std::nullopt; }
        const auto pdfPoint = mapping.ElementToPdfPoint(elementPoint);
        if (!pdfPoint) { return std::nullopt; }
        return urpdf::PendingTextPosition{ std::get<2>(nearestScore), *pdfPoint };
    }

    void PageSelectionController::UpdatePageTextDrag(foundation::Point position)
    {
        auto session = m_pageTextDrag->press.session.lock();
        if (!session) { return; }
        m_pageTextDrag->position = position;
        if (!m_pageTextDrag->moved)
        {
            const auto pressed = m_pageTextDrag->press.position;
            constexpr float dragThreshold = 3.0f;
            if (std::abs(position.X - pressed.X) < dragThreshold && std::abs(position.Y - pressed.Y) < dragThreshold) { return; }
            m_pageTextDrag->moved = true;
            ClearPageImageSelection(session);
            if (m_pageTextScrollTimer) { m_pageTextScrollTimer.Start(); }
        }

        const auto target = PageTextPositionAtPointer(session, position);
        if (!target) { return; }
        if (m_pageTextDrag->byWord)
        {
            auto& points = session->m_wordSelectionPoints;
            if (!points || points->focus == *target) { return; }
            CancelSelectionCopy(session);
            points->focus = *target;
            UpdateWordTextSelection(session);
            return;
        }

        if (!session->m_textSelection) { return; }
        auto selection = *session->m_textSelection;
        auto const& slot = session->m_pageText[target->page];
        const bool ready = slot.State() == urpdf::PageTextState::ready;
        const auto fallback = target->page < selection.anchor.page ? 0 : urpdf::kPageEnd;
        selection.focus = { target->page, ready ? urpdf::HitTest(slot.Text(), target->point) : fallback };
        const auto pending = ready || slot.State() == urpdf::PageTextState::failed ? std::nullopt : target;
        if (selection == session->m_textSelection && pending == session->m_pendingTextFocus) { return; }

        CancelSelectionCopy(session);
        session->m_pendingTextFocus = pending;
        SetPageTextSelection(session, selection);
        if (session->m_pendingTextFocus) { EnsurePageText(session, target->page, true); }
    }

    void PageSelectionController::ScrollPageTextDragAtEdge()
    {
        if (IsClosed() || !m_pageTextDrag || !m_pageTextDrag->moved
            || (m_host.isViewStatePending && m_host.isViewStatePending()))
        {
            return;
        }
        const auto session = m_pageTextDrag->press.session.lock();
        const auto presented = m_host.presentedSession ? m_host.presentedSession() : nullptr;
        if (!session || presented != session) { return; }

        const auto viewer = m_host.pdfScrollViewer;
        const auto position = m_pageTextDrag->position;
        const auto offsetX = viewer.HorizontalOffset();
        const auto offsetY = viewer.VerticalOffset();
        const auto targetX = urpdf::SelectionEdgeScrollOffset(position.X, viewer.ViewportWidth(), offsetX, viewer.ScrollableWidth());
        const auto targetY = urpdf::SelectionEdgeScrollOffset(position.Y, viewer.ViewportHeight(), offsetY, viewer.ScrollableHeight());
        if (!targetX && !targetY) { return; }

        const foundation::IReference<double> scrollX = targetX && *targetX != offsetX ? foundation::IReference<double>{ *targetX } : nullptr;
        const foundation::IReference<double> scrollY = targetY && *targetY != offsetY ? foundation::IReference<double>{ *targetY } : nullptr;
        if (scrollX || scrollY)
        {
            if (m_host.notifyNavigation) { m_host.notifyNavigation(); }
            if (viewer.ChangeView(scrollX, scrollY, nullptr, true)) { return; }
        }

        // ViewChanged tracks the caret while scrolling. At a limit a newly rendered
        // page can still move the caret after the last offset change.
        if (m_pageTextDrag) { UpdatePageTextDrag(position); }
    }

    void PageSelectionController::EndPageTextDrag(bool released)
    {
        auto drag = std::move(*m_pageTextDrag);
        m_pageTextDrag.reset();
        if (m_pageTextScrollTimer) { m_pageTextScrollTimer.Stop(); }
        if (drag.manipulationLayer)
        {
            drag.manipulationLayer.ManipulationMode(xaml::Input::ManipulationModes::System);
        }
        drag.capture.ReleasePointerCapture(drag.pointer);
        const auto session = drag.press.session.lock();
        if (!session) { return; }
        if (drag.byWord) { UpdateWordTextSelection(session); }
        else if (!drag.moved)
        {
            ClearPageTextSelection(session);
            if (released && drag.pointer.PointerDeviceType() == winrt::Microsoft::UI::Input::PointerDeviceType::Mouse)
            {
                m_lastPageTextClick = drag.press;
            }
        }
    }
}
