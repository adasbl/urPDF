#include "pch.h"
#ifdef URPDF_RENDER_BENCHMARK
#include "Rendering/RenderBenchmark.h"
#endif

// Corresponding
#include "Controllers/DocumentViewportController.h"

// Project
#include "Controllers/PageSelectionController.h"
#include "Core/ZoomScale.h"
#include "Rendering/PageOverlayController.h"
#include "Rendering/PageRenderController.h"
#include "Rendering/PdfPageRasterizer.h"

// Standard C++
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

// Windows SDK / WinRT
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Media.Animation.h>

namespace controls = winrt::Microsoft::UI::Xaml::Controls;
namespace media    = winrt::Microsoft::UI::Xaml::Media;

namespace
{
    void AnimateSidebarCentering(controls::ScrollViewer const& viewer, double contentWidth, double widthChange)
    {
        if (widthChange == 0) { return; }
        BOOL enabled = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && !enabled) { return; }

        const double shift = urpdf::SidebarCenteringShift(viewer.ViewportWidth(), contentWidth,
            viewer.HorizontalOffset(), widthChange);
        if (std::abs(shift) < 0.5) { return; }

        // SplitView changes the grid width immediately, then translates ContentRoot
        // by a full pane width. Undo the immediate centering change and ease it
        // back to zero with WinUI's OpenInlineLeft / Closed transition.
        namespace animation = winrt::Microsoft::UI::Xaml::Media::Animation;
        media::TranslateTransform transform;
        viewer.RenderTransform(transform);
        animation::LinearDoubleKeyFrame start;
        start.KeyTime(animation::KeyTimeHelper::FromTimeSpan(std::chrono::milliseconds(0)));
        start.Value(shift);
        animation::KeySpline spline;
        spline.ControlPoint1({ 0.0f, 0.35f });
        spline.ControlPoint2({ 0.15f, 1.0f });
        animation::SplineDoubleKeyFrame end;
        end.KeySpline(spline);
        end.KeyTime(animation::KeyTimeHelper::FromTimeSpan(std::chrono::milliseconds(widthChange < 0 ? 200 : 100)));
        end.Value(0);
        animation::DoubleAnimationUsingKeyFrames motion;
        motion.KeyFrames().Append(start);
        motion.KeyFrames().Append(end);
        motion.FillBehavior(animation::FillBehavior::Stop);
        animation::Storyboard::SetTarget(motion, transform);
        animation::Storyboard::SetTargetProperty(motion, L"X");
        animation::Storyboard storyboard;
        storyboard.Children().Append(motion);
        storyboard.Begin();
    }

    void ZoomAroundViewportCenter(controls::ScrollViewer const& scrollViewer, float targetZoom)
    {
        const double currentZoom = scrollViewer.ZoomFactor();
        const double halfViewportWidth = scrollViewer.ViewportWidth() / 2.0;
        const double halfViewportHeight = scrollViewer.ViewportHeight() / 2.0;
        const double centerX = (scrollViewer.HorizontalOffset() + halfViewportWidth) / currentZoom;
        const double centerY = (scrollViewer.VerticalOffset() + halfViewportHeight) / currentZoom;

        scrollViewer.ChangeView(
            (std::max)(0.0, centerX * targetZoom - halfViewportWidth),
            (std::max)(0.0, centerY * targetZoom - halfViewportHeight),
            targetZoom);
    }

    void StepZoom(controls::ScrollViewer const& scrollViewer, double baseLayoutScale, bool zoomIn)
    {
        const double minZoom = scrollViewer.MinZoomFactor();
        const double maxZoom = scrollViewer.MaxZoomFactor();
        const double currentZoom = scrollViewer.ZoomFactor();
        const double effectiveZoom = urpdf::EffectiveZoom(baseLayoutScale, currentZoom);
        const auto preset = zoomIn ? urpdf::NextZoomIn(effectiveZoom) : urpdf::NextZoomOut(effectiveZoom);
        const double presetZoom = preset ? urpdf::ZoomFactorForEffectiveZoom(baseLayoutScale, *preset) : 0.0;
        // Beyond the last preset, step to the ScrollViewer bound (below 10% for oversized sheets).
        const double targetZoom = std::clamp(presetZoom > 0.0 ? presetZoom : (zoomIn ? maxZoom : minZoom), minZoom, maxZoom);
        if (zoomIn ? targetZoom <= currentZoom : targetZoom >= currentZoom) { return; }

        ZoomAroundViewportCenter(scrollViewer, static_cast<float>(targetZoom));
    }
}

namespace winrt::urPDF::implementation
{
    DocumentViewportController::DocumentViewportController(Host host)
        : m_host(std::move(host))
    {
        std::weak_ptr<bool> weakAlive = m_alive;

        if (m_host.fitPageSplitButton)
        {
            m_fitButtonLoadedToken = m_host.fitPageSplitButton.Loaded([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired() && !IsClosed())
                {
                    SyncFitPageSplitButtonVisuals();
                }
            });
            m_fitButtonIsEnabledChangedToken = m_host.fitPageSplitButton.IsEnabledChanged([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired() && !IsClosed())
                {
                    SyncFitPageSplitButtonVisuals();
                    if (m_host.dispatcher)
                    {
                        m_host.dispatcher.TryEnqueue([this, weakAlive]()
                        {
                            if (!weakAlive.expired() && !IsClosed())
                            {
                                SyncFitPageSplitButtonVisuals();
                            }
                        });
                    }
                }
            });
        }

        if (m_host.pdfScrollViewer)
        {
            m_scrollViewerLayoutUpdatedToken = m_host.pdfScrollViewer.LayoutUpdated([this, weakAlive](auto const&, auto const&)
            {
                if (!weakAlive.expired())
                {
                    QueuePendingViewStateSave();
                }
            });
        }
    }

    DocumentViewportController::~DocumentViewportController()
    {
        Shutdown();
    }

    bool DocumentViewportController::IsClosed() const
    {
        return !m_alive || (m_host.isClosed && m_host.isClosed());
    }

    void DocumentViewportController::Shutdown() noexcept
    {
        if (!m_alive) { return; }
        m_alive.reset();
        CancelPendingViewStateSave();
        if (m_host.fitPageSplitButton && m_fitButtonLoadedToken)
        {
            try { m_host.fitPageSplitButton.Loaded(std::exchange(m_fitButtonLoadedToken, {})); } catch (...) {}
        }
        if (m_host.fitPageSplitButton && m_fitButtonIsEnabledChangedToken)
        {
            try { m_host.fitPageSplitButton.IsEnabledChanged(std::exchange(m_fitButtonIsEnabledChangedToken, {})); } catch (...) {}
        }
        if (m_host.pdfScrollViewer && m_scrollViewerLayoutUpdatedToken)
        {
            try { m_host.pdfScrollViewer.LayoutUpdated(std::exchange(m_scrollViewerLayoutUpdatedToken, {})); } catch (...) {}
        }
        m_presentedSession.reset();
        m_pageRepeaterItems = nullptr;
        m_host.overlayController = nullptr;
        m_host.renderController = nullptr;
        m_host.selectionController = nullptr;
    }

    int DocumentViewportController::LayoutRotation() const noexcept
    {
        return m_layoutRotation;
    }

    bool DocumentViewportController::IsViewStatePending() const noexcept
    {
        return m_viewStateGuard.IsPending();
    }

    bool DocumentViewportController::IsBusyWithNonRestoreViewChange() const noexcept
    {
        return m_viewStateGuard.IsPending() && !m_pendingLayoutViewSaveSession.expired()
            && m_viewRestorePhase == ViewRestorePhase::None;
    }

    std::shared_ptr<PdfDocumentSession> DocumentViewportController::PresentedSession() const noexcept
    {
        return m_presentedSession.lock();
    }

    bool DocumentViewportController::CanTransferSession(std::shared_ptr<PdfDocumentSession> const& session,
        bool isSelectedTab, bool allowViewRestore)
    {
        const bool restoringSavedView = allowViewRestore && m_viewRestorePhase != ViewRestorePhase::None
            && m_pendingLayoutViewSaveSession.lock() == session;
        if (!session->m_layoutLoaded
            || (m_viewStateGuard.IsPending() && m_pendingLayoutViewSaveSession.lock() == session && !restoringSavedView))
        {
            return false;
        }

        if (isSelectedTab)
        {
            if (restoringSavedView) { return true; }
            return m_presentedSession.lock() == session && m_viewStateGuard.CanSave(session->m_documentId)
                && (session->m_pagecount == 0 || HasViewGeometry(session));
        }
        return true;
    }

    void DocumentViewportController::DetachSessionPresentation(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (m_presentedSession.lock() == session || m_pendingLayoutViewSaveSession.lock() == session)
        {
            CancelPendingViewStateSave();
            m_presentedSession.reset();
        }
    }

    void DocumentViewportController::ResetPresentation()
    {
        CancelPendingViewStateSave();
        m_presentedSession.reset();
    }

    void DocumentViewportController::PresentEmptyView()
    {
        const auto operation = DeferViewStateSave(nullptr);
        m_presentedSession.reset();
        m_host.pagesRepeater.ItemsSource(nullptr);
        m_pageRepeaterItems = nullptr;

        if (m_host.setDisplayPageNumber) { m_host.setDisplayPageNumber(0); }
        if (m_host.setDisplayPageCount) { m_host.setDisplayPageCount(0); }
        m_host.pagesLayout.PageSizes(nullptr);
        m_host.pdfScrollViewer.MaxZoomFactor(static_cast<float>(urpdf::MaxEffectiveZoom));
        m_pendingLayoutViewZoom = 1.0;
        m_host.pdfScrollViewer.ChangeView(0.0, 0.0, 1.0f, true);
        FinishViewStateChange(nullptr, operation);
    }

    void DocumentViewportController::SuspendZoomForDocumentOpen()
    {
        m_zoomWasEnabled = m_host.pdfScrollViewer.ZoomMode() == controls::ZoomMode::Enabled;
        m_host.pdfScrollViewer.ZoomMode(controls::ZoomMode::Disabled);
    }

    void DocumentViewportController::ResumeZoomAfterDocumentOpen()
    {
        if (m_zoomWasEnabled)
        {
            m_host.pdfScrollViewer.ZoomMode(controls::ZoomMode::Enabled);
        }
        m_zoomWasEnabled = false;
    }

    void DocumentViewportController::RebuildPagesContainer(std::shared_ptr<PdfDocumentSession> const& session,
        std::vector<PageSlot> const& pages, urpdf::ViewStateGuard::Operation operation)
    {
        if (!IsCurrentViewOperation(session, operation)) { return; }
        if (m_host.overlayController) { m_host.overlayController->ClearPageOverlays(); }
        m_presentedSession.reset();
        const int currentRotation = session->m_viewState.rotation;
        const bool bookView = session->m_viewState.bookView;

        const bool swapDimensions = NormalizeRotation(currentRotation) == 90 || NormalizeRotation(currentRotation) == 270;
        constexpr double dipPerPdfPoint = 96.0 / 72.0;

        std::vector<urpdf::PageSize> unscaledSizes;
        unscaledSizes.reserve(pages.size());
        for (auto const& page : pages)
        {
            unscaledSizes.push_back({ std::abs(static_cast<double>(page.pdfBounds.x1 - page.pdfBounds.x0)) * dipPerPdfPoint,
                std::abs(static_cast<double>(page.pdfBounds.y1 - page.pdfBounds.y0)) * dipPerPdfPoint });
        }
        session->m_baseLayoutScale = urpdf::CalculateBaseLayoutScale(unscaledSizes);

        auto pageSizes = winrt::single_threaded_vector<foundation::Size>();
        for (auto const& size : unscaledSizes)
        {
            const double width = (swapDimensions ? size.height : size.width) * session->m_baseLayoutScale;
            const double height = (swapDimensions ? size.width : size.height) * session->m_baseLayoutScale;
            pageSizes.Append(foundation::Size{ static_cast<float>((std::max)(1.0, width)), static_cast<float>((std::max)(1.0, height)) });
        }

        m_host.pdfScrollViewer.MaxZoomFactor(static_cast<float>(urpdf::MaxZoomFactorForBase(session->m_baseLayoutScale)));
        m_layoutRotation = NormalizeRotation(currentRotation);
        m_host.pagesLayout.ColumnCount(bookView ? 2 : 1);
        m_host.pagesLayout.PageSizes(pageSizes.GetView());

        m_pageRepeaterItems = winrt::single_threaded_observable_vector<foundation::IInspectable>();
        for (size_t i = 0; i < pages.size(); ++i)
        {
            m_pageRepeaterItems.Append(winrt::box_value(static_cast<int32_t>(i)));
        }

        m_host.pagesRepeater.ItemsSource(m_pageRepeaterItems);
        m_host.pdfScrollViewer.UpdateLayout();
        if (!IsCurrentViewOperation(session, operation)) { return; }
        m_presentedSession = session;

        if (m_host.overlayController)
        {
            for (int32_t i = 0; i < static_cast<int32_t>(pages.size()); ++i)
            {
                if (auto element = m_host.pagesRepeater.TryGetElement(i))
                {
                    m_host.overlayController->ConfigurePageElement(element, static_cast<std::size_t>(i));
                }
            }
        }
    }

    void DocumentViewportController::ReadViewGeometry(std::shared_ptr<PdfDocumentSession> const& session,
        std::vector<urpdf::PageRect>& pages, urpdf::ViewportGeometry& viewport)
    {
        auto const& layoutRects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout)->PageRects();
        const std::size_t knownPages = (std::min)(layoutRects.size(), static_cast<std::size_t>((std::max)(session->m_pagecount, 0)));

        pages.clear();
        pages.reserve(knownPages);
        for (std::size_t i = 0; i < knownPages; ++i)
        {
            auto const& rect = layoutRects[i];
            pages.push_back({ rect.X, rect.Y, rect.Width, rect.Height });
        }

        auto scrollViewer = m_host.pdfScrollViewer;
        const auto repeaterOffset = m_host.pagesRepeater.ActualOffset();
        viewport = {};
        viewport.offsetX = scrollViewer.HorizontalOffset();
        viewport.offsetY = scrollViewer.VerticalOffset();
        viewport.width = scrollViewer.ViewportWidth();
        viewport.height = scrollViewer.ViewportHeight();
        viewport.zoom = scrollViewer.ZoomFactor();
        viewport.contentX = repeaterOffset.x;
        viewport.contentY = repeaterOffset.y;
        viewport.scrollableWidth = scrollViewer.ScrollableWidth();
        viewport.scrollableHeight = scrollViewer.ScrollableHeight();
    }

    std::optional<int32_t> DocumentViewportController::VisiblePageNumber(std::shared_ptr<PdfDocumentSession> const& session)
    {
        std::vector<urpdf::PageRect> pages;
        urpdf::ViewportGeometry viewport;
        ReadViewGeometry(session, pages, viewport);
        return urpdf::CurrentPageNumber(pages, viewport);
    }

    std::optional<urpdf::DocumentViewState> DocumentViewportController::CaptureViewState(std::shared_ptr<PdfDocumentSession> const& session)
    {
        std::vector<urpdf::PageRect> pages;
        urpdf::ViewportGeometry viewport;
        ReadViewGeometry(session, pages, viewport);

        auto state = urpdf::CaptureViewAnchor(pages, viewport);
        if (state)
        {
            state->rotation = session->m_viewState.rotation;
            state->bookView = session->m_viewState.bookView;
        }
        return state;
    }

    void DocumentViewportController::SaveViewState(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session || IsClosed() || !m_viewStateGuard.CanSave(session->m_documentId) || m_presentedSession.lock() != session) { return; }

        const double zoom = m_host.pdfScrollViewer.ZoomFactor();
        if (std::isfinite(zoom) && zoom > 0.0)
        {
            session->m_viewState.zoom = zoom;
        }

        if (m_pendingLayoutViewSaveSession.lock() == session || !HasViewGeometry(session))
        {
            return;
        }

        if (auto state = CaptureViewState(session))
        {
            session->m_viewState.anchorPage = state->anchorPage;
            session->m_viewState.anchorX = state->anchorX;
            session->m_viewState.anchorY = state->anchorY;
            session->m_viewState.viewportX = state->viewportX;
            session->m_viewState.viewportY = state->viewportY;
            session->m_hasViewAnchor = true;
        }
    }

    void DocumentViewportController::SavePresentedViewState()
    {
        SaveViewState(m_presentedSession.lock());
    }

    bool DocumentViewportController::HasViewGeometry(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session || IsClosed() || m_presentedSession.lock() != session) { return false; }

        auto layout = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout);
        return session->m_pagecount > 0
            && layout->PageRects().size() == static_cast<std::size_t>(session->m_pagecount)
            && m_layoutRotation == NormalizeRotation(session->m_viewState.rotation)
            && layout->ColumnCount() == (session->m_viewState.bookView ? 2 : 1)
            && m_host.pdfScrollViewer.ViewportWidth() > 0.0 && m_host.pdfScrollViewer.ViewportHeight() > 0.0;
    }

    void DocumentViewportController::UpdatePageCounter(std::shared_ptr<PdfDocumentSession> const& session)
    {
        if (!session || !m_viewStateGuard.CanSave(session->m_documentId) || !HasViewGeometry(session)) { return; }

        if (auto pageNumber = VisiblePageNumber(session))
        {
            session->m_currentPageIndex = *pageNumber;
            if (m_host.setDisplayPageNumber) { m_host.setDisplayPageNumber(*pageNumber); }
        }
    }

    void DocumentViewportController::RestoreViewState(std::shared_ptr<PdfDocumentSession> const& session)
    {
        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (IsClosed() || !session || activeSession != session) { return; }

        if (m_host.renderController) { m_host.renderController->CancelPendingZoomRender(); }
        const auto operation = DeferViewStateSave(session);
        m_pendingRestoreState = session->m_viewState;
        m_pendingRestoreHasAnchor = session->m_hasViewAnchor;
        m_viewRestorePhase = ViewRestorePhase::Layout;

        if (m_host.overlayController) { m_host.overlayController->ClearPageOverlays(); }
        m_presentedSession.reset();
        m_host.pagesRepeater.ItemsSource(nullptr);
        m_pageRepeaterItems = nullptr;
        if (m_host.emptyTabDropZone) { m_host.emptyTabDropZone.Visibility(xaml::Visibility::Collapsed); }
        if (m_host.setDisplayPageCount) { m_host.setDisplayPageCount(session->m_pagecount); }
        if (m_host.setDisplayPageNumber) { m_host.setDisplayPageNumber(session->m_pagecount > 0 ? session->m_currentPageIndex : 0); }
        FinishViewStateChange(session, operation);
    }

    urpdf::ViewStateGuard::Operation DocumentViewportController::DeferViewStateSave(std::shared_ptr<PdfDocumentSession> const& session,
        bool keepRenderView)
    {
        CancelPendingViewStateSave();
        if (!keepRenderView && m_host.renderController) { m_host.renderController->DetachRenderView(); }
        m_pendingLayoutViewSaveSession = session;
        return m_viewStateGuard.Begin(session ? session->m_documentId : 0);
    }

    bool DocumentViewportController::IsCurrentViewOperation(std::shared_ptr<PdfDocumentSession> const& session,
        urpdf::ViewStateGuard::Operation operation)
    {
        if (IsClosed() || !m_viewStateGuard.IsCurrent(operation)
            || operation.documentId != (session ? session->m_documentId : 0)
            || m_pendingLayoutViewSaveSession.lock() != session)
        {
            return false;
        }

        auto activeSession = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        return session ? activeSession == session : !activeSession;
    }

    void DocumentViewportController::FinishViewStateChange(std::shared_ptr<PdfDocumentSession> const& session,
        urpdf::ViewStateGuard::Operation operation)
    {
        if (!IsCurrentViewOperation(session, operation)) { return; }
        m_viewOperationReady = true;
        if (m_host.updateTitleBarPassthroughRegions) { m_host.updateTitleBarPassthroughRegions(); }
        QueuePendingViewStateSave();
    }

    void DocumentViewportController::CancelPendingViewStateSave()
    {
        m_viewStateRenderingRevoker.revoke();
        m_viewStateGuard.Cancel();
        m_pendingLayoutViewSaveSession.reset();
        m_pendingLayoutViewOffsetX.reset();
        m_pendingLayoutViewOffsetY.reset();
        m_pendingLayoutViewZoom.reset();
        m_pendingViewSnapshot.reset();
        m_pendingRestoreState.reset();
        m_pendingRestoreHasAnchor = false;
        m_pendingPageFit.reset();
        m_viewRestorePhase = ViewRestorePhase::None;
        m_viewOperationReady = false;
        m_layoutViewSaveQueued = false;
        m_isViewChanging = false;
        m_pageNavigationPending = false;
        m_fitAfterNavigation = false;
    }

    void DocumentViewportController::QueuePendingViewStateSave()
    {
        auto session = m_pendingLayoutViewSaveSession.lock();
        const auto operation = m_viewStateGuard.CurrentOperation();
        if (!m_viewOperationReady || m_layoutViewSaveQueued || !IsCurrentViewOperation(session, operation)
            || (session && !session->m_layoutLoaded))
        {
            return;
        }

        m_layoutViewSaveQueued = true;
        std::weak_ptr<bool> weakAlive = m_alive;
        m_viewStateRenderingRevoker = media::CompositionTarget::Rendering(winrt::auto_revoke,
            [this, weakAlive, weakSession = std::weak_ptr<PdfDocumentSession>(session), operation](auto const&, auto const&)
            {
                if (weakAlive.expired()) { return; }
                auto session = weakSession.lock();
                if (!IsCurrentViewOperation(session, operation)) { return; }
                m_viewStateRenderingRevoker.revoke();
                const bool queued = m_host.dispatcher && m_host.dispatcher.TryEnqueue(dispatching::DispatcherQueuePriority::Low,
                    [this, weakAlive, weakSession, operation]
                    {
                        if (weakAlive.expired()) { return; }
                        auto session = weakSession.lock();
                        if (!IsCurrentViewOperation(session, operation)) { return; }
                        m_layoutViewSaveQueued = false;
                        AdvanceViewStateChange(session, operation);
                    });
                if (!queued && IsCurrentViewOperation(session, operation))
                {
                    m_layoutViewSaveQueued = false;
                }
            });
    }

    void DocumentViewportController::AdvanceViewStateChange(std::shared_ptr<PdfDocumentSession> const& session,
        urpdf::ViewStateGuard::Operation operation)
    {
        if (!IsCurrentViewOperation(session, operation) || !m_viewOperationReady) { return; }
        auto scrollViewer = m_host.pdfScrollViewer;

        if (m_viewRestorePhase == ViewRestorePhase::Layout)
        {
            auto const& target = *m_pendingRestoreState;
            session->m_viewState.rotation = NormalizeRotation(target.rotation);
            session->m_viewState.bookView = target.bookView;
            RebuildPagesContainer(session, session->m_renderedPages, operation);
            if (!IsCurrentViewOperation(session, operation)) { return; }
            if (m_host.renderController) { m_host.renderController->RestoreSlotsFromCache(session); }
            if (m_host.setDisplayPageCount) { m_host.setDisplayPageCount(session->m_pagecount); }
            if (session->m_pagecount > 0)
            {
                m_pendingRestoreState->anchorPage = std::clamp(target.anchorPage, 1, session->m_pagecount);
            }
            m_viewRestorePhase = ViewRestorePhase::Geometry;
        }

        if (m_isViewChanging || (session && session->m_pagecount > 0 && !HasViewGeometry(session))
            || scrollViewer.ViewportWidth() <= 0.0 || scrollViewer.ViewportHeight() <= 0.0)
        {
            m_pendingViewSnapshot.reset();
            QueuePendingViewStateSave();
            return;
        }

        if (m_viewRestorePhase == ViewRestorePhase::Geometry)
        {
            const auto& target = *m_pendingRestoreState;
            const double minZoom = scrollViewer.MinZoomFactor();
            const double maxZoom = scrollViewer.MaxZoomFactor();
            double zoom = std::isfinite(target.zoom) && target.zoom > 0.0 ? target.zoom : 1.0;
            if ((m_pendingRestoreHasAnchor || m_pendingPageFit) && session->m_activeFit)
            {
                std::vector<urpdf::PageRect> pages;
                urpdf::ViewportGeometry viewport;
                ReadViewGeometry(session, pages, viewport);
                if (auto fit = urpdf::CalculatePageFitView(pages,
                    m_pendingPageFit ? m_pendingPageFit->pageNumber : target.anchorPage, target.bookView,
                    *session->m_activeFit, viewport.width, viewport.height, minZoom, maxZoom))
                {
                    zoom = fit->zoom;
                }
            }
            else if (!m_pendingRestoreHasAnchor && session->m_pagecount > 0)
            {
                std::vector<urpdf::PageRect> pages;
                urpdf::ViewportGeometry viewport;
                ReadViewGeometry(session, pages, viewport);
                if (auto initialZoom = urpdf::CalculateInitialZoom(pages, target.bookView,
                    viewport.width, viewport.height, session->m_baseLayoutScale, minZoom, maxZoom))
                {
                    zoom = *initialZoom;
                    m_pendingPageFit = PendingPageFit{ 1, target.bookView };
                }
            }
#ifdef URPDF_RENDER_BENCHMARK
            const auto zoomMilli = RenderBenchmark::Option(L"URPDF_BENCH_ZOOM", 0, 1000000);
            if (zoomMilli > 0 && session->m_baseLayoutScale > 0)
            {
                zoom = zoomMilli / (1000.0 * session->m_baseLayoutScale);
                m_pendingPageFit.reset();
            }
#endif
            m_pendingLayoutViewZoom = static_cast<float>(std::clamp(zoom, minZoom, maxZoom));
            m_viewRestorePhase = ViewRestorePhase::Zoom;
            m_pendingViewSnapshot.reset();
            // The new layout is already measurable. If the zoom is unchanged
            // this pass can be the first of the two stable geometry samples.
            if (scrollViewer.ZoomFactor() != *m_pendingLayoutViewZoom)
            {
                scrollViewer.ChangeView(nullptr, nullptr, static_cast<float>(*m_pendingLayoutViewZoom), true);
                QueuePendingViewStateSave();
                return;
            }
        }

        if (m_pendingLayoutViewZoom && std::abs(scrollViewer.ZoomFactor() - *m_pendingLayoutViewZoom) > 0.001)
        {
            m_pendingViewSnapshot.reset();
            scrollViewer.ChangeView(nullptr, nullptr, static_cast<float>(*m_pendingLayoutViewZoom), true);
            QueuePendingViewStateSave();
            return;
        }

        urpdf::ScrollOffsets restoredOffsets;
        if (m_pendingPageFit && session && session->m_pagecount > 0)
        {
            std::vector<urpdf::PageRect> pages;
            urpdf::ViewportGeometry viewport;
            ReadViewGeometry(session, pages, viewport);
            restoredOffsets = urpdf::CalculatePageFitScrollOffsets(
                pages, viewport, m_pendingPageFit->pageNumber, m_pendingPageFit->bookView).value_or(urpdf::ScrollOffsets{});
        }
        else if (m_pendingRestoreState && m_pendingRestoreHasAnchor && session->m_pagecount > 0)
        {
            std::vector<urpdf::PageRect> pages;
            urpdf::ViewportGeometry viewport;
            ReadViewGeometry(session, pages, viewport);
            restoredOffsets = urpdf::RestoreViewAnchor(*m_pendingRestoreState, pages, viewport).value_or(urpdf::ScrollOffsets{});
        }
        if (m_viewRestorePhase == ViewRestorePhase::Offsets)
        {
            m_pendingLayoutViewOffsetX = restoredOffsets.x;
            m_pendingLayoutViewOffsetY = restoredOffsets.y;
        }

        const double targetX = m_pendingLayoutViewOffsetX ? std::clamp(*m_pendingLayoutViewOffsetX, 0.0, (std::max)(0.0, scrollViewer.ScrollableWidth())) : scrollViewer.HorizontalOffset();
        const double targetY = m_pendingLayoutViewOffsetY ? std::clamp(*m_pendingLayoutViewOffsetY, 0.0, (std::max)(0.0, scrollViewer.ScrollableHeight())) : scrollViewer.VerticalOffset();
        if (std::abs(scrollViewer.HorizontalOffset() - targetX) > 0.5 || std::abs(scrollViewer.VerticalOffset() - targetY) > 0.5)
        {
            m_pendingViewSnapshot.reset();
            scrollViewer.ChangeView(targetX, targetY, nullptr, true);
            QueuePendingViewStateSave();
            return;
        }

        const auto offset = m_host.pagesRepeater.ActualOffset();
        const std::array<double, 10> snapshot{
            scrollViewer.HorizontalOffset(), scrollViewer.VerticalOffset(), scrollViewer.ZoomFactor(),
            scrollViewer.ViewportWidth(), scrollViewer.ViewportHeight(), scrollViewer.ScrollableWidth(), scrollViewer.ScrollableHeight(),
            offset.x, offset.y, m_host.pagesRepeater.ActualHeight() };
        if (!m_pendingViewSnapshot || *m_pendingViewSnapshot != snapshot)
        {
            m_pendingViewSnapshot = snapshot;
            QueuePendingViewStateSave();
            return;
        }

        // No second layout transition is necessary when both stable samples
        // already have the requested offsets. Keep the full wait after any move.
        if (m_viewRestorePhase == ViewRestorePhase::Zoom &&
            (scrollViewer.HorizontalOffset() != restoredOffsets.x || scrollViewer.VerticalOffset() != restoredOffsets.y))
        {
            m_pendingLayoutViewOffsetX = restoredOffsets.x;
            m_pendingLayoutViewOffsetY = restoredOffsets.y;
            m_viewRestorePhase = ViewRestorePhase::Offsets;
            m_pendingViewSnapshot.reset();
            scrollViewer.ChangeView(restoredOffsets.x, restoredOffsets.y, nullptr, true);
            QueuePendingViewStateSave();
            return;
        }

        if (!m_viewStateGuard.Complete(operation)) { return; }
        m_pendingLayoutViewSaveSession.reset();
        m_pendingLayoutViewOffsetX.reset();
        m_pendingLayoutViewOffsetY.reset();
        m_pendingLayoutViewZoom.reset();
        m_pendingViewSnapshot.reset();
        m_pendingRestoreState.reset();
        m_pendingRestoreHasAnchor = false;
        m_pendingPageFit.reset();
        m_viewRestorePhase = ViewRestorePhase::None;
        m_viewOperationReady = false;
        const bool isOpening = m_host.isOpeningDocument && m_host.isOpeningDocument();
        if (session)
        {
            // The restore/fit operation has settled. Debouncing here would request
            // an entire fitted sheet at the previous (possibly much larger) zoom.
            session->m_renderZoom = scrollViewer.ZoomFactor();
            if (!isOpening && m_host.renderController) { m_host.renderController->UpdateRenderZoom(session, session->m_renderZoom, false); }
            if (session->m_pagecount == 0)
            {
                session->m_currentPageIndex = 0;
                if (m_host.setDisplayPageNumber) { m_host.setDisplayPageNumber(0); }
            }
            else
            {
                UpdatePageCounter(session);
            }
            SaveViewState(session);
            if (!isOpening && m_host.renderController) { m_host.renderController->RenderVisiblePagesAsync(); }
            if (m_host.viewSettled) { m_host.viewSettled(); }
        }
        if (m_host.updateTitleBarPassthroughRegions) { m_host.updateTitleBarPassthroughRegions(); }
        if (m_host.renderController) { m_host.renderController->RequestDpiRefreshIfPending(); }
    }

    void DocumentViewportController::PrepareSidebarResize(double widthChange)
    {
        auto session = m_presentedSession.lock();
        if (!session || !HasViewGeometry(session)) { return; }
        auto viewer = m_host.pdfScrollViewer;
        viewer.RenderTransform(nullptr);
        if (session->m_activeFit != urpdf::PageFitMode::Horizontal)
        {
            AnimateSidebarCentering(viewer, m_host.pagesRepeater.ActualWidth() * viewer.ZoomFactor(), widthChange);
        }

        if (m_viewStateGuard.IsPending())
        {
            // A second resize can arrive after the previous target zoom was computed.
            if (m_pendingLayoutViewSaveSession.lock() == session &&
                (m_pendingRestoreState || m_pendingPageFit) && m_viewRestorePhase != ViewRestorePhase::Layout)
            {
                if (!m_pendingRestoreState) { m_pendingRestoreState = session->m_viewState; }
                m_pendingRestoreHasAnchor = session->m_hasViewAnchor;
                m_pendingLayoutViewOffsetX.reset();
                m_pendingLayoutViewOffsetY.reset();
                m_pendingLayoutViewZoom.reset();
                m_pendingViewSnapshot.reset();
                m_viewRestorePhase = ViewRestorePhase::Geometry;
                QueuePendingViewStateSave();
            }
            return;
        }
        // Never restore a transient position from an animated ChangeView.
        if (m_pageNavigationPending || m_isViewChanging)
        {
            m_fitAfterNavigation = session->m_activeFit.has_value();
            return;
        }
        SaveViewState(session);
        if (!session->m_hasViewAnchor) { return; }

        // Reuse the measured pages. The next layout pass supplies the new viewport.
        auto operation = DeferViewStateSave(session, true);
        m_pendingRestoreState = session->m_viewState;
        m_pendingRestoreHasAnchor = true;
        m_viewRestorePhase = ViewRestorePhase::Geometry;
        FinishViewStateChange(session, operation);
    }

    bool DocumentViewportController::IsPageVisible(int32_t page) const
    {
        auto const& rects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout)->PageRects();
        if (page < 1 || static_cast<size_t>(page) > rects.size()) { return false; }
        auto const& rect = rects[page - 1];
        const auto offset = m_host.pagesRepeater.ActualOffset();
        auto viewer = m_host.pdfScrollViewer;
        const double zoom = viewer.ZoomFactor();
        const double left = (rect.X + offset.x) * zoom - viewer.HorizontalOffset();
        const double top = (rect.Y + offset.y) * zoom - viewer.VerticalOffset();
        return left < viewer.ViewportWidth() && left + rect.Width * zoom > 0 &&
            top < viewer.ViewportHeight() && top + rect.Height * zoom > 0;
    }

    bool DocumentViewportController::ScrollToPage(int32_t page, double x, double y)
    {
        auto const& pageRects = winrt::get_self<winrt::urPDF::implementation::PdfPageLayout>(m_host.pagesLayout)->PageRects();
        if (page < 1 || static_cast<std::size_t>(page) > pageRects.size()) { return false; }

        auto scrollViewer = m_host.pdfScrollViewer;
        const double zoom = scrollViewer.ZoomFactor();
        if (!std::isfinite(zoom) || zoom <= 0.0) { return false; }

        const auto& rect = pageRects[page - 1];
        const auto offset = m_host.pagesRepeater.ActualOffset();
        const double pageTop = (rect.Y + offset.y) * zoom +
            urpdf::PageTargetOffset(y, rect.Height * zoom, scrollViewer.ViewportHeight());
        const double targetOffset = std::clamp(pageTop, 0.0, (std::max)(0.0, scrollViewer.ScrollableHeight()));
        const double left = (rect.X + offset.x + rect.Width * x) * zoom;
        const double currentX = scrollViewer.HorizontalOffset();
        const bool outside = x >= 0 && (left < currentX || left > currentX + scrollViewer.ViewportWidth());
        const double pageLeft = (rect.X + offset.x) * zoom +
            urpdf::PageTargetOffset(x, rect.Width * zoom, scrollViewer.ViewportWidth());
        const double targetX = outside ? std::clamp(pageLeft, 0.0, (std::max)(0.0, scrollViewer.ScrollableWidth())) : currentX;
        if (std::abs(targetX - currentX) < 0.5 && std::abs(targetOffset - scrollViewer.VerticalOffset()) < 0.5)
        {
            return false;
        }
        if (m_host.renderController) { m_host.renderController->NotifyNavigation(); }
        m_pageNavigationPending = true;
        if (!scrollViewer.ChangeView(outside ? winrt::box_value(targetX).as<foundation::IReference<double>>() : nullptr,
            targetOffset, nullptr))
        {
            m_pageNavigationPending = false;
        }
        return m_pageNavigationPending;
    }

    void DocumentViewportController::HandlePageNumberBoxValueChanged(controls::NumberBoxValueChangedEventArgs const& args)
    {
        if (m_viewStateGuard.IsPending()) { return; }
        if (std::isnan(args.NewValue())) { return; }

        const int32_t newPage = static_cast<int32_t>(std::round(args.NewValue()));
        const int32_t currentDisplayPage = m_host.displayPageNumber ? m_host.displayPageNumber() : 0;
        if (newPage == currentDisplayPage) { return; }

        if (auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr)
        {
            const int totalPages = session->m_pagecount;
            if (totalPages > 1 && newPage >= 1 && newPage <= totalPages)
            {
                ScrollToPage(newPage);
            }
        }
    }

    void DocumentViewportController::HandleNextPageButtonClick()
    {
        if (auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr)
        {
            const int currentPage = session->m_currentPageIndex;
            const int totalPages = session->m_pagecount;
            const int pagesPerRow = session->m_viewState.bookView ? 2 : 1;
            const int totalRows = (totalPages + pagesPerRow - 1) / pagesPerRow;
            const int currentRow = (currentPage - 1) / pagesPerRow;

            if (totalRows > 1 && currentRow + 1 < totalRows)
            {
                ScrollToPage((currentRow + 1) * pagesPerRow + 1);
            }
        }
    }

    void DocumentViewportController::HandlePreviousPageButtonClick()
    {
        if (auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr)
        {
            const int currentPage = session->m_currentPageIndex;
            const int totalPages = session->m_pagecount;
            const int pagesPerRow = session->m_viewState.bookView ? 2 : 1;
            const int totalRows = (totalPages + pagesPerRow - 1) / pagesPerRow;
            const int currentRow = (currentPage - 1) / pagesPerRow;

            if (totalRows > 1 && currentRow > 0)
            {
                ScrollToPage((currentRow - 1) * pagesPerRow + 1);
            }
        }
    }

    void DocumentViewportController::HandleScrollViewerViewChanged(controls::ScrollViewer const& scrollViewer,
        controls::ScrollViewerViewChangedEventArgs const& args)
    {
        if (m_host.selectionController) { m_host.selectionController->ClearLastPageTextClick(); }
        m_isViewChanging = args.IsIntermediate();
        if (!m_isViewChanging) { m_pageNavigationPending = false; }
        if (m_viewStateGuard.IsPending())
        {
            m_pendingViewSnapshot.reset();
            QueuePendingViewStateSave();
            return;
        }

        const double currentZoom = scrollViewer.ZoomFactor();
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (session)
        {
            if (m_presentedSession.lock() != session || !m_viewStateGuard.CanSave(session->m_documentId)) { return; }

            if (std::abs(currentZoom - session->m_viewState.zoom) > 0.00001) { session->m_activeFit.reset(); }
            if (m_host.renderController) { m_host.renderController->TryRecordFirstVisiblePage(session); }

            const bool isOpening = m_host.isOpeningDocument && m_host.isOpeningDocument();
            if (!isOpening && m_host.renderController)
            {
                m_host.renderController->UpdateRenderZoom(session, currentZoom, args.IsIntermediate());
            }

            SaveViewState(session);
            UpdatePageCounter(session);
            if (!m_isViewChanging && std::exchange(m_fitAfterNavigation, false) && session->m_activeFit)
            {
                PrepareSidebarResize(0);
            }

            if (!isOpening && m_host.renderController)
            {
                m_host.renderController->RenderVisiblePagesAsync();
            }
            if (m_host.selectionController)
            {
                m_host.selectionController->HandleViewChanged();
            }
        }
    }

    void DocumentViewportController::HandleRotateButtonClick()
    {
        RotateClockwise();
    }

    void DocumentViewportController::RotateClockwise()
    {
        Rotate(90);
    }

    void DocumentViewportController::RotateCounterclockwise()
    {
        Rotate(270);
    }

    void DocumentViewportController::Rotate(int degrees)
    {
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        const bool isOpening = m_host.isOpeningDocument && m_host.isOpeningDocument();
        if (!session || isOpening) { return; }

        SaveViewState(session);
        if (m_host.selectionController)
        {
            m_host.selectionController->ClearPageTextSelection(session);
            m_host.selectionController->ClearPageImageSelection(session);
        }
        const auto operation = DeferViewStateSave(session);
        session->m_activeFit.reset();
        session->m_viewState.rotation = NormalizeRotation(session->m_viewState.rotation + degrees);

        const std::uint64_t generation = session->m_renderGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
        for (auto& slot : session->m_renderedPages)
        {
            slot.bitmap.reset();
            slot.state = PageRenderState::unloaded;
            slot.generation = generation;
        }

        RebuildPagesContainer(session, session->m_renderedPages, operation);
        FinishViewStateChange(session, operation);
        if (m_host.renderController) { m_host.renderController->RenderVisiblePagesAsync(); }
    }

    void DocumentViewportController::HandleZoomInButtonClick()
    {
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session) { return; }

        StepZoom(m_host.pdfScrollViewer, session->m_baseLayoutScale, true);
    }

    void DocumentViewportController::HandleZoomOutButtonClick()
    {
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session) { return; }

        StepZoom(m_host.pdfScrollViewer, session->m_baseLayoutScale, false);
    }

    void DocumentViewportController::ResetZoom()
    {
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session) { return; }

        auto scrollViewer = m_host.pdfScrollViewer;
        const float targetZoom = static_cast<float>(std::clamp(
            urpdf::ZoomFactorForEffectiveZoom(session->m_baseLayoutScale, 1.0),
            static_cast<double>(scrollViewer.MinZoomFactor()), static_cast<double>(scrollViewer.MaxZoomFactor())));
        if (scrollViewer.ZoomFactor() == targetZoom) { return; }

        ZoomAroundViewportCenter(scrollViewer, targetZoom);
    }

    void DocumentViewportController::UpdateFitPageSplitButtonPresentation()
    {
        const bool fitHorizontally = m_lastPageFitMode == urpdf::PageFitMode::Horizontal;
        m_host.fitVerticallyIcon.Visibility(fitHorizontally ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
        m_host.fitHorizontallyIcon.Visibility(fitHorizontally ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        const wchar_t* label = fitHorizontally ? L"Fit horizontally" : L"Fit vertically";
        controls::ToolTipService::SetToolTip(m_host.fitPageSplitButton, winrt::box_value(label));
        xaml::Automation::AutomationProperties::SetName(m_host.fitPageSplitButton, label);
    }

    void DocumentViewportController::SyncFitPageSplitButtonVisuals()
    {
        if (IsClosed()) { return; }
        auto splitButton = m_host.fitPageSplitButton;
        if (!splitButton) { return; }

        // Work around WinUI SplitButton staying in the Disabled visual state after IsEnabled flips true.
        xaml::VisualStateManager::GoToState(splitButton, splitButton.IsEnabled() ? L"Normal" : L"Disabled", false);

        // Inset SplitButton background grids inside its 1px outer border to match Button's InnerBorderEdge sizing.
        std::vector<xaml::DependencyObject> pending;
        pending.push_back(splitButton);
        while (!pending.empty())
        {
            auto current = pending.back();
            pending.pop_back();
            if (auto grid = current.try_as<controls::Grid>())
            {
                const auto name = grid.Name();
                if (name == L"PrimaryBackgroundGrid")
                {
                    grid.Margin(xaml::Thickness{ 1.0, 1.0, 1.0, 1.0 });
                    grid.CornerRadius(xaml::CornerRadius{ 3.0, 0.0, 0.0, 3.0 });
                }
                else if (name == L"SecondaryBackgroundGrid")
                {
                    grid.Margin(xaml::Thickness{ 0.0, 1.0, 1.0, 1.0 });
                    grid.CornerRadius(xaml::CornerRadius{ 0.0, 3.0, 3.0, 0.0 });
                }
            }
            const int childCount = media::VisualTreeHelper::GetChildrenCount(current);
            for (int i = 0; i < childCount; ++i)
            {
                pending.push_back(media::VisualTreeHelper::GetChild(current, i));
            }
        }
    }

    void DocumentViewportController::ApplyPageFit(urpdf::PageFitMode mode)
    {
        const bool isOpening = m_host.isOpeningDocument && m_host.isOpeningDocument();
        if (IsClosed() || isOpening) { return; }
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session || !session->m_layoutLoaded || session->m_pagecount <= 0) { return; }
        if (m_viewStateGuard.IsPending() && (m_pendingRestoreState || !m_pendingPageFit)) { return; }
        if (!HasViewGeometry(session)) { return; }

        std::vector<urpdf::PageRect> pages;
        urpdf::ViewportGeometry viewport;
        ReadViewGeometry(session, pages, viewport);

        const int currentPage = std::clamp(
            urpdf::CurrentPageNumber(pages, viewport).value_or(session->m_currentPageIndex),
            1, session->m_pagecount);

        auto scrollViewer = m_host.pdfScrollViewer;
        const auto fit = urpdf::CalculatePageFitView(
            pages, currentPage, session->m_viewState.bookView, mode,
            viewport.width, viewport.height,
            static_cast<double>(scrollViewer.MinZoomFactor()),
            static_cast<double>(scrollViewer.MaxZoomFactor()));
        if (!fit) { return; }

        if (m_host.renderController) { m_host.renderController->CancelPendingZoomRender(); }
        // Fit keeps the same document and rotation. Leave the old tiles for the normal zoom swap.
        const auto operation = DeferViewStateSave(session, true);
        session->m_activeFit = mode;
        m_pendingPageFit = PendingPageFit{ currentPage, session->m_viewState.bookView };
        m_pendingLayoutViewZoom = static_cast<float>(fit->zoom);
        m_viewRestorePhase = ViewRestorePhase::Zoom;
        m_pendingViewSnapshot.reset();
        scrollViewer.ChangeView(nullptr, nullptr, static_cast<float>(*m_pendingLayoutViewZoom), true);
        FinishViewStateChange(session, operation);
    }

    void DocumentViewportController::HandleFitPageSplitButtonClick()
    {
        ApplyPageFit(m_lastPageFitMode);
    }

    void DocumentViewportController::HandleFitVerticallyMenuItemClick()
    {
        m_lastPageFitMode = urpdf::PageFitMode::Vertical;
        UpdateFitPageSplitButtonPresentation();
        ApplyPageFit(m_lastPageFitMode);
    }

    void DocumentViewportController::HandleFitHorizontallyMenuItemClick()
    {
        m_lastPageFitMode = urpdf::PageFitMode::Horizontal;
        UpdateFitPageSplitButtonPresentation();
        ApplyPageFit(m_lastPageFitMode);
    }

    void DocumentViewportController::HandleBookViewButtonClick()
    {
        auto session = m_host.selectedSession ? m_host.selectedSession() : nullptr;
        if (!session) { return; }

        SaveViewState(session);
        session->m_viewState.bookView = !session->m_viewState.bookView;
        if (!session->m_hasViewAnchor)
        {
            session->m_viewState.anchorPage = session->m_currentPageIndex;
            session->m_viewState.anchorX = 0.0;
            session->m_viewState.anchorY = 0.0;
            session->m_viewState.viewportX = 0.0;
            session->m_viewState.viewportY = 0.0;
            session->m_hasViewAnchor = true;
        }
        RestoreViewState(session);
    }
}
