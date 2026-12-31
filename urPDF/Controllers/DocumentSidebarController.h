#pragma once

#include "Core/BitmapLru.h"
#include "Pdf/MuPdfDocument.h"
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <atomic>
#include <map>
#include <memory>

namespace winrt::urPDF::implementation
{
    namespace controls = winrt::Microsoft::UI::Xaml::Controls;
    namespace imaging = winrt::Microsoft::UI::Xaml::Media::Imaging;
    class DocumentViewportController;
    class PdfDocumentSession;

    class DocumentSidebarController final
    {
    public:
        DocumentSidebarController(DocumentViewportController& viewport, controls::SplitView split,
            controls::Primitives::ToggleButton toggle, controls::SelectorBar tabs,
            controls::ListView pages, controls::TreeView tree, controls::TextBlock status);
        ~DocumentSidebarController();

        void SetDocument(std::shared_ptr<PdfDocumentSession> const& session);
        void SetPage(int page);
        void FinishThumbnailNavigation();

    private:
        void UpdatePane();
        void Refresh();
        void LoadOutline();
        void ShowOutline();
        void SelectCurrent();
        void Navigate(int page, double x = 0, double y = 0);
        void PumpThumbnails();
        void Cancel();

        DocumentViewportController& m_viewport;
        controls::SplitView m_split;
        controls::Primitives::ToggleButton m_toggle;
        controls::SelectorBar m_tabs;
        controls::ListView m_pages;
        controls::TreeView m_tree;
        controls::TextBlock m_status;
        std::weak_ptr<PdfDocumentSession> m_session;
        std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
        std::shared_ptr<std::atomic<bool>> m_cancel;
        bool m_open{};
        bool m_navigatingFromThumbnail{};
        int m_page{}, m_rotation{};
        bool m_busy{};
        std::map<int, winrt::Microsoft::UI::Xaml::UIElement> m_frames;
        std::map<int, controls::Image> m_waiting;
        urpdf::BitmapLru<imaging::WriteableBitmap> m_cache{ 12 * 1024 * 1024 };
        std::optional<std::vector<urpdf::OutlineEntry>> m_outline;
        std::vector<controls::TreeViewNode> m_nodes;
    };
}
