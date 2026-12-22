#include "pch.h"

// Corresponding
#include "Rendering/PageOverlayController.h"

// Project
#include "Core/BackgroundWork.h"
#include "LinkHitArea.h"
#include "Pdf/MuPdfDocument.h"
#include "Rendering/MuPdfWorkQueue.h"
#include "Rendering/PdfPageRasterizer.h"

// Standard C++
#include <utility>

// Windows SDK / WinRT
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace foundation = winrt::Windows::Foundation;
namespace media      = winrt::Microsoft::UI::Xaml::Media;

namespace
{
    struct PageLinksResult
    {
        std::vector<urpdf::PageLink> links;
        bool loaded{ false };
    };
}

namespace winrt::urPDF::implementation
{
    PageOverlayController::PageOverlayController(Host host)
        : m_host(std::move(host))
    {
    }

    PageOverlayController::~PageOverlayController()
    {
        Shutdown();
    }

    bool PageOverlayController::IsClosed() const
    {
        return !m_alive || (m_host.isClosed && m_host.isClosed());
    }

    void PageOverlayController::Shutdown() noexcept
    {
        if (!m_alive) { return; }
        m_alive.reset();
        try
        {
            ClearPageOverlays();
        }
        catch (...)
        {
            for (auto& [element, entry] : m_pageOverlays)
            {
                if (entry)
                {
                    entry->sizeChangedRevoker.revoke();
                    entry->state.Clear();
                    entry->bitmap.reset();
                    entry->session.reset();
                }
            }
            m_pageOverlays.clear();
        }
        m_tiles.Shutdown();
        m_host.runtime.reset();
        m_host.workCancelled.reset();
    }

    PageOverlayElement const* PageOverlayController::TryGetOverlay(xaml::UIElement const& element) const
    {
        if (!element) { return nullptr; }
        const auto found = m_pageOverlays.find(element);
        return found != m_pageOverlays.end() ? found->second.get() : nullptr;
    }

    std::map<xaml::UIElement, std::shared_ptr<PageOverlayElement>> const& PageOverlayController::Overlays() const noexcept
    {
        return m_pageOverlays;
    }

    controls::Canvas PageOverlayController::TileCanvasFor(urpdf::PageRenderTarget& page,
        PageBitmap const& base, std::uint64_t generation) const
    {
        const auto element = m_host.pagesRepeater.TryGetElement(page.base.pageIndex);
        const auto entry = TryGetOverlay(element);
        if (!entry || !entry->state.Mapping()) { return nullptr; }
        const auto binding = entry->state.CurrentBinding();
        if (!binding || binding->documentId != page.base.documentId || binding->generation != generation
            || binding->pageIndex != page.base.pageIndex) { return nullptr; }
        const auto parts = TryGetPageElementParts(element);
        if (!parts || parts->image.Source() != base.source) { return nullptr; }

        // Match the exact arranged size used by the overlay mapping, including
        // layout rounding. The grid removes the page border before mapping.
        const auto size = entry->state.DisplaySize();
        page.rect.width = size.width + page.border.left + page.border.right;
        page.rect.height = size.height + page.border.top + page.border.bottom;
        return parts->tiles;
    }

    void PageOverlayController::ReleasePageOverlay(xaml::UIElement const& element)
    {
        auto found = m_pageOverlays.find(element);
        if (found != m_pageOverlays.end())
        {
            auto& entry = *found->second;
            entry.sizeChangedRevoker.revoke();
            entry.state.Clear();
            entry.bitmap.reset();
            entry.session.reset();
            m_pageOverlays.erase(found);
        }
        if (auto parts = TryGetPageElementParts(element))
        {
            m_tiles.Release(parts->tiles);
            ClearPageElement(*parts);
        }
    }

    void PageOverlayController::ClearPageOverlays(std::uint64_t documentId)
    {
        if (m_host.onBeforeClearOverlays)
        {
            m_host.onBeforeClearOverlays(documentId);
        }
        std::vector<xaml::UIElement> elements;
        elements.reserve(m_pageOverlays.size());
        for (auto const& [element, entry] : m_pageOverlays)
        {
            const auto binding = entry->state.CurrentBinding();
            if (documentId == 0 || (binding && binding->documentId == documentId)) { elements.push_back(element); }
        }
        for (auto const& element : elements) { ReleasePageOverlay(element); }
    }

    void PageOverlayController::RefreshPageOverlay(xaml::UIElement const& element, urpdf::PageOverlayState::Binding binding)
    {
        auto found = m_pageOverlays.find(element);
        if (found == m_pageOverlays.end() || !found->second->state.IsCurrent(binding)) { return; }
        auto& entry = *found->second;
        auto session = entry.session.lock();
        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        const int layoutRotation = m_host.layoutRotation ? m_host.layoutRotation() : 0;
        if (IsClosed() || !session || session->m_documentId != binding.documentId
            || session->m_renderGeneration.load(std::memory_order_acquire) != binding.generation
            || activeSession != session
            || layoutRotation != NormalizeRotation(session->m_viewState.rotation)
            || m_host.pagesRepeater.GetElementIndex(element) != binding.pageIndex)
        {
            ReleasePageOverlay(element);
            return;
        }
        const auto parts = TryGetPageElementParts(element);
        if (!parts) { ReleasePageOverlay(element); return; }
        if (!entry.bitmap || parts->image.Source() != entry.bitmap->source)
        {
            m_tiles.Release(parts->tiles);
            entry.bitmap.reset();
            entry.state.ClearRaster(binding);
            ClearPageOverlay(*parts, &entry);
            UpdatePageOverlayClip(*parts);
            return;
        }

        const urpdf::ElementSize size{ parts->content.ActualWidth(), parts->content.ActualHeight() };
        const auto previousSize = entry.state.DisplaySize();
        if (size.width != previousSize.width || size.height != previousSize.height)
        {
            // Page-specific features rebuild their drawings for the new mapping.
            ClearPageOverlay(*parts, &entry);
        }
        entry.state.Resize(binding, size);
        auto const& mapping = entry.state.Mapping();
        UpdatePageOverlayClip(*parts, mapping);
        if (!mapping) { return; }
        if (!entry.imageAreasBuilt)
        {
            DrawPageImageAreas(parts->imageAreas, *mapping, *session, binding.pageIndex, m_useWindowsAccentColorForSelection);
            entry.imageAreasBuilt = true;
        }
        if (!entry.searchHighlightsBuilt)
        {
            DrawPageSearchMatches(parts->searchHighlights, *mapping, *session, binding.pageIndex);
            entry.searchHighlightsBuilt = true;
        }
        if (!entry.selectionBuilt)
        {
            DrawPageSelection(parts->highlights, *mapping, *session, binding.pageIndex, m_useWindowsAccentColorForSelection);
            entry.selectionBuilt = true;
        }
        if (!entry.linkAreasBuilt
            && binding.pageIndex >= 0 && static_cast<std::size_t>(binding.pageIndex) < session->m_pageLinks.size()
            && session->m_pageLinks[binding.pageIndex].State() == urpdf::PageLinksState::ready)
        {
            BuildPageLinkAreas(element, entry, session, binding);
        }
    }

    void PageOverlayController::RefreshRealizedPageOverlays()
    {
        // Snapshot only realized elements; configuration may release entries.
        std::vector<xaml::UIElement> elements;
        elements.reserve(m_pageOverlays.size());
        for (auto const& [element, entry] : m_pageOverlays) { elements.push_back(element); }
        for (auto const& element : elements)
        {
            const auto index = m_host.pagesRepeater.GetElementIndex(element);
            if (index < 0) { ReleasePageOverlay(element); }
            else { ConfigurePageElement(element, static_cast<std::size_t>(index)); }
        }
    }

    std::optional<urpdf::PageCoordinateMapping> PageOverlayController::TryGetPageCoordinateMapping(int32_t pageIndex)
    {
        if (IsClosed() || pageIndex < 0) { return std::nullopt; }
        auto element = m_host.pagesRepeater.TryGetElement(pageIndex);
        auto found = m_pageOverlays.find(element);
        if (found == m_pageOverlays.end()) { return std::nullopt; }
        const auto binding = found->second->state.CurrentBinding();
        if (!binding) { return std::nullopt; }
        RefreshPageOverlay(element, *binding);
        found = m_pageOverlays.find(element);
        if (found == m_pageOverlays.end() || !found->second->state.IsCurrent(*binding)) { return std::nullopt; }
        return found->second->state.Mapping();
    }

    void PageOverlayController::ConfigurePageElement(xaml::UIElement const& element, std::size_t pageIndex)
    {
        auto parts = TryGetPageElementParts(element);
        if (!parts) { ReleasePageOverlay(element); return; }
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (IsClosed() || !session
            || pageIndex >= session->m_renderedPages.size()
            || m_host.pagesRepeater.GetElementIndex(element) != static_cast<int32_t>(pageIndex))
        {
            ReleasePageOverlay(element);
            return;
        }

        auto found = m_pageOverlays.find(element);
        if (found == m_pageOverlays.end())
        {
            found = m_pageOverlays.emplace(element, std::make_shared<PageOverlayElement>()).first;
        }
        auto entry = found->second;
        const auto previousBinding = entry->state.CurrentBinding();
        const auto binding = entry->state.Bind(session->m_documentId, static_cast<int>(pageIndex),
            session->m_renderGeneration.load(std::memory_order_acquire));
        if (!binding) { ReleasePageOverlay(element); return; }
        if (previousBinding != binding)
        {
            entry->sizeChangedRevoker.revoke();
            m_tiles.Release(parts->tiles);
            ClearPageElement(*parts, entry.get());
            entry->bitmap.reset();
            entry->session = session;
            std::weak_ptr<bool> weakAlive = m_alive;
            entry->sizeChangedRevoker = parts->content.SizeChanged(winrt::auto_revoke,
                [this, weakAlive, weakElement = winrt::make_weak(element),
                    weakEntry = std::weak_ptr<PageOverlayElement>(entry), binding = *binding](auto const&, auto const&)
                {
                    if (weakAlive.expired()) { return; }
                    auto element = weakElement.get();
                    auto entry = weakEntry.lock();
                    if (!element || !entry) { return; }
                    const auto found = m_pageOverlays.find(element);
                    if (found == m_pageOverlays.end() || found->second != entry) { return; }
                    RefreshPageOverlay(element, binding);
                    if (m_host.onPageResized) { m_host.onPageResized(); }
                });
        }

        auto const& page = session->m_renderedPages[pageIndex];
        // A failed/pending replacement may leave a valid older bitmap visible.
        if (!page.bitmap || !page.bitmap->source)
        {
            entry->bitmap.reset();
            entry->state.ClearRaster(*binding);
            m_tiles.Release(parts->tiles);
            ClearPageElement(*parts, entry.get());
            return;
        }
        const bool bitmapChanged = !entry->bitmap || entry->bitmap->source != page.bitmap->source;
        if (bitmapChanged)
        {
            m_tiles.Release(parts->tiles);
            ClearPageOverlay(*parts, entry.get());
        }
        if (parts->image.Source() != page.bitmap->source)
        {
            controls::Image freshImage;
            freshImage.Stretch(media::Stretch::Uniform);
            freshImage.HorizontalAlignment(xaml::HorizontalAlignment::Stretch);
            freshImage.VerticalAlignment(xaml::VerticalAlignment::Stretch);
            freshImage.Source(page.bitmap->source);
            parts->image.Source(nullptr);
            parts->content.Children().SetAt(0, freshImage);
            parts->image = freshImage;
        }
        if (bitmapChanged || !entry->bitmap)
        {
            entry->bitmap = page.bitmap;
            entry->state.SetRaster(*binding, entry->bitmap->geometry,
                { parts->content.ActualWidth(), parts->content.ActualHeight() });
        }
        RefreshPageOverlay(element, *binding);
        EnsurePageLinks(session, static_cast<int32_t>(pageIndex));
        if ((session->m_textSelection && urpdf::PageSelectionCarets(*session->m_textSelection, binding->pageIndex))
            || (session->m_selectedImage && session->m_selectedImage->page == binding->pageIndex))
        {
            if (m_host.ensurePageText) { m_host.ensurePageText(session, binding->pageIndex); }
        }
        parts->border.Opacity(1.0);
        if (m_host.onPageConfigured) { m_host.onPageConfigured(session); }
    }

    void PageOverlayController::EnsurePageLinks(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
    {
        if (IsClosed() || m_isPageLinksLoadRunning || !m_host.workCancelled
            || m_host.workCancelled->load(std::memory_order_acquire) || !m_host.runtime
            || pageIndex < 0 || static_cast<std::size_t>(pageIndex) >= session->m_pageLinks.size()) { return; }
        auto& slot = session->m_pageLinks[pageIndex];
        if (slot.State() != urpdf::PageLinksState::notLoaded) { return; }
        auto registration = m_host.runtime->Work().TryRegister();
        if (!registration) { return; }
        const auto requestId = *slot.BeginLoad();
        m_isPageLinksLoadRunning = true;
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
                    PageLinksResult result;
                    if (cancelled->load(std::memory_order_acquire)) { return result; }
                    urpdf::RunDocumentOperation(session->m_documentMutex, session->m_renderGeneration, generation, [&]
                        {
                            if (cancelled->load(std::memory_order_acquire)) { return; }
                            result.links = urpdf::CollectPageLinks(context.get(), session->m_doc, pageIndex);
                            result.loaded = true;
                        });
                    return result;
                },
                [this, weakAlive, weakSession, cancelled, dispatcher, documentId, pageIndex, requestId]
                (std::optional<PageLinksResult> result, std::exception_ptr error)
                {
                    PageLinksResult completed;
                    if (result) { completed = std::move(*result); }
                    TryPublishResult(dispatcher, cancelled,
                        [this, weakAlive, weakSession, cancelled, documentId, pageIndex, requestId, completed = std::move(completed), error]() mutable
                        {
                            if (weakAlive.expired() || cancelled->load(std::memory_order_acquire)) { return; }
                            CompletePageLinksLoad(weakSession, documentId, pageIndex, requestId,
                                std::move(completed.links), completed.loaded, error);
                        });
                });
        }
        catch (...)
        {
            CompletePageLinksLoad(weakSession, documentId, pageIndex, requestId, {}, false, std::current_exception());
        }
    }

    void PageOverlayController::CompletePageLinksLoad(std::weak_ptr<PdfDocumentSession> const& weakSession, std::uint64_t documentId,
        int32_t pageIndex, std::uint64_t requestId, std::vector<urpdf::PageLink> links, bool loaded, std::exception_ptr error)
    {
        m_isPageLinksLoadRunning = false;
        if (IsClosed()) { return; }
        try
        {
            auto session = weakSession.lock();
            const bool belongsToWindow = session && m_host.ownsDocument && m_host.ownsDocument(session, documentId);
            if (belongsToWindow && pageIndex >= 0 && static_cast<std::size_t>(pageIndex) < session->m_pageLinks.size())
            {
                session->m_pageLinks[pageIndex].Complete(requestId, std::move(links), loaded, error != nullptr);
            }
            // Also schedules pending pages after this job, including an explicit
            // retry if a generation change discarded it AFTER the last configure.
            // A transferred tab resets its pending slots before the new owner
            // configures them; request IDs reject any old owner's completion.
            RefreshRealizedPageOverlays();
        }
        catch (...)
        {
#ifdef _DEBUG
            OutputDebugStringW(L"urPDF: page link completion could not be applied.\n");
#endif
        }
    }

    void PageOverlayController::BuildPageLinkAreas(xaml::UIElement const& element, PageOverlayElement& entry,
        std::shared_ptr<PdfDocumentSession> const& session, urpdf::PageOverlayState::Binding binding)
    {
        const auto parts = TryGetPageElementParts(element);
        const auto& mapping = entry.state.Mapping();
        if (!parts || !mapping) { return; }
        std::weak_ptr<bool> weakAlive = m_alive;
        for (auto const& link : session->m_pageLinks[binding.pageIndex].Links())
        {
            const auto rect = mapping->PdfToElementRect(link.rect);
            if (!rect) { continue; }
            auto area = winrt::make<LinkHitArea>();
            area.Width(rect->width);
            area.Height(rect->height);
            controls::Canvas::SetLeft(area, rect->x);
            controls::Canvas::SetTop(area, rect->y);
            xaml::Automation::AutomationProperties::SetName(area, link.kind == urpdf::PageLinkKind::external
                ? winrt::to_hstring(link.uri) : L"Page " + winrt::to_hstring(link.targetPageIndex + 1));
            area.Tapped([this, weakAlive, weakElement = winrt::make_weak(element), binding, link]
                (foundation::IInspectable const&, xaml::Input::TappedRoutedEventArgs const& args)
                {
                    if (weakAlive.expired() || IsClosed()) { return; }
                    auto element = weakElement.get();
                    if (!element) { return; }
                    auto overlay = m_pageOverlays.find(element);
                    if (overlay == m_pageOverlays.end() || !overlay->second->state.IsCurrent(binding)) { return; }
                    auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
                    if (!activeSession || activeSession->m_documentId != binding.documentId
                        || activeSession->m_renderGeneration.load(std::memory_order_acquire) != binding.generation) { return; }
                    if (m_host.onLinkActivated) { m_host.onLinkActivated(); }
                    args.Handled(true);
                    if (link.kind == urpdf::PageLinkKind::external) { LaunchExternalUriAsync(link.uri); }
                    else if (m_host.scrollToPage) { m_host.scrollToPage(link.targetPageIndex + 1); }
                });
            parts->overlay.Children().Append(area);
        }
        entry.linkAreasBuilt = true;
    }

    void PageOverlayController::RefreshSearchHighlights(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
    {
        if (IsClosed() || !session || pageIndex < 0) { return; }
        auto element = m_host.pagesRepeater.TryGetElement(pageIndex);
        auto found = m_pageOverlays.find(element);
        if (found == m_pageOverlays.end() || found->second->session.lock() != session) { return; }
        if (const auto binding = found->second->state.CurrentBinding())
        {
            found->second->searchHighlightsBuilt = false;
            RefreshPageOverlay(element, *binding);
        }
    }

    void PageOverlayController::RefreshAllSearchHighlights(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (IsClosed() || !session) { return; }
        std::vector<std::pair<xaml::UIElement, urpdf::PageOverlayState::Binding>> targets;
        targets.reserve(m_pageOverlays.size());
        for (auto const& [element, entry] : m_pageOverlays)
        {
            if (entry->session.lock() != session) { continue; }
            if (const auto binding = entry->state.CurrentBinding())
            {
                entry->searchHighlightsBuilt = false;
                targets.emplace_back(element, *binding);
            }
        }
        for (auto const& [element, binding] : targets)
        {
            RefreshPageOverlay(element, binding);
        }
    }

    void PageOverlayController::RefreshTextSelection(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
    {
        auto element = m_host.pagesRepeater.TryGetElement(pageIndex);
        auto found = m_pageOverlays.find(element);
        if (found == m_pageOverlays.end() || found->second->session.lock() != session) { return; }
        if (const auto binding = found->second->state.CurrentBinding())
        {
            found->second->selectionBuilt = false;
            RefreshPageOverlay(element, *binding);
        }
    }

    void PageOverlayController::RefreshImageSelection(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex)
    {
        auto element = m_host.pagesRepeater.TryGetElement(pageIndex);
        auto found = m_pageOverlays.find(element);
        if (found == m_pageOverlays.end() || found->second->session.lock() != session) { return; }
        if (const auto binding = found->second->state.CurrentBinding())
        {
            found->second->imageAreasBuilt = false;
            RefreshPageOverlay(element, *binding);
        }
    }

    void PageOverlayController::SetUseWindowsAccentColor(bool useWindowsAccentColor)
    {
        m_useWindowsAccentColorForSelection = useWindowsAccentColor;
        for (auto const& [element, entry] : m_pageOverlays)
        {
            if (const auto parts = TryGetPageElementParts(element))
            {
                ApplyPageSelectionStyle(parts->highlights, useWindowsAccentColor);
                ApplyPageImageSelectionStyle(parts->imageAreas, useWindowsAccentColor);
            }
        }
    }
}
