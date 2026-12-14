#pragma once

// Project
#include "Core/PageCoordinateMapping.h"
#include "Core/PageLinks.h"
#include "Core/PageOverlayState.h"
#include "Core/PageRenderView.h"
#include "Pdf/MuPdfRuntime.h"
#include "Rendering/PageOverlayRenderer.h"
#include "Rendering/PageTileLayer.h"
#include "Rendering/PdfDocumentSession.h"

// Standard C++
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

namespace winrt::urPDF::implementation
{
    namespace xaml        = winrt::Microsoft::UI::Xaml;
    namespace controls    = winrt::Microsoft::UI::Xaml::Controls;
    namespace dispatching = winrt::Microsoft::UI::Dispatching;

    class PageOverlayController final
    {
    public:
        struct Host
        {
            dispatching::DispatcherQueue dispatcher{ nullptr };
            controls::ItemsRepeater pagesRepeater{ nullptr };
            std::shared_ptr<urpdf::MuPdfRuntime> runtime;
            std::shared_ptr<std::atomic<bool>> workCancelled;

            std::function<bool()> isClosed;
            std::function<std::shared_ptr<PdfDocumentSession>()> selectedSession;
            std::function<bool(std::shared_ptr<PdfDocumentSession> const&, std::uint64_t)> ownsDocument;
            std::function<int()> layoutRotation;
            std::function<void(std::uint64_t)> onBeforeClearOverlays;
            std::function<void()> onLinkActivated;
            std::function<void(int32_t)> scrollToPage;
            std::function<void(std::shared_ptr<PdfDocumentSession> const&, int32_t)> ensurePageText;
            std::function<void(std::shared_ptr<PdfDocumentSession> const&)> onPageConfigured;
            std::function<void()> onPageResized;
        };

        explicit PageOverlayController(Host host);
        ~PageOverlayController();

        PageOverlayController(PageOverlayController const&) = delete;
        PageOverlayController& operator=(PageOverlayController const&) = delete;

        void Shutdown() noexcept;

        controls::Canvas TileCanvasFor(urpdf::PageRenderTarget& page, PageBitmap const& base, std::uint64_t generation) const;
        PageTileLayer& Tiles() noexcept { return m_tiles; }
        void ConfigurePageElement(xaml::UIElement const& element, std::size_t pageIndex);
        void ReleasePageOverlay(xaml::UIElement const& element);
        void ClearPageOverlays(std::uint64_t documentId = 0);
        void RefreshPageOverlay(xaml::UIElement const& element, urpdf::PageOverlayState::Binding binding);
        void RefreshRealizedPageOverlays();
        std::optional<urpdf::PageCoordinateMapping> TryGetPageCoordinateMapping(int32_t pageIndex);

        void RefreshSearchHighlights(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex);
        void RefreshAllSearchHighlights(std::shared_ptr<PdfDocumentSession> const& session);
        void RefreshTextSelection(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex);
        void RefreshImageSelection(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex);
        void SetUseWindowsAccentColor(bool useWindowsAccentColor);

        PageOverlayElement const* TryGetOverlay(xaml::UIElement const& element) const;
        std::map<xaml::UIElement, std::shared_ptr<PageOverlayElement>> const& Overlays() const noexcept;

    private:
        bool IsClosed() const;
        void EnsurePageLinks(std::shared_ptr<PdfDocumentSession> const& session, int32_t pageIndex);
        void CompletePageLinksLoad(std::weak_ptr<PdfDocumentSession> const& weakSession, std::uint64_t documentId,
            int32_t pageIndex, std::uint64_t requestId, std::vector<urpdf::PageLink> links, bool loaded, std::exception_ptr error);
        void BuildPageLinkAreas(xaml::UIElement const& element, PageOverlayElement& entry,
            std::shared_ptr<PdfDocumentSession> const& session, urpdf::PageOverlayState::Binding binding);

        Host m_host;
        PageTileLayer m_tiles;
        std::shared_ptr<bool> m_alive{ std::make_shared<bool>(true) };
        std::map<xaml::UIElement, std::shared_ptr<PageOverlayElement>> m_pageOverlays;
        bool m_isPageLinksLoadRunning{ false };
        bool m_useWindowsAccentColorForTextSelection{ true };
    };
}
