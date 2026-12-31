#pragma once

#include "Core/BitmapLru.h"
#include "Pdf/MuPdfDocument.h"
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <atomic>
#include <map>
#include <optional>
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
            controls::Primitives::ToggleButton toggle, controls::ListBox tabs,
            controls::ListView pages, controls::TreeView tree, controls::TextBlock status);
        ~DocumentSidebarController();

        void SetDocument(std::shared_ptr<PdfDocumentSession> const& session);
        void SetFullscreen(bool active);
        void SetPage(int page);
        void FinishNavigation();
        void ResumeNavigation();
        void ClearDocumentCache(std::uint64_t id);

    private:
        void UpdatePane(bool allowAnimation = true);
        void Refresh();
        void LoadOutline();
        void ShowOutline();
        void SelectCurrent(bool scroll = true);
        void Navigate(int page, std::optional<size_t> entry = {});
        void PumpThumbnails();
        void Cancel();

        DocumentViewportController& m_viewport;
        controls::SplitView m_split;
        controls::Primitives::ToggleButton m_toggle;
        controls::ListBox m_tabs;
        controls::ListView m_pages;
        controls::TreeView m_tree;
        controls::TextBlock m_status;
        controls::Primitives::ToggleButton::Checked_revoker m_toggleChecked;
        controls::Primitives::ToggleButton::Unchecked_revoker m_toggleUnchecked;
        controls::Primitives::ToggleButton::Click_revoker m_toggleClick;
        controls::SplitView::SizeChanged_revoker m_splitSizeChanged;
        controls::SplitView::PaneClosed_revoker m_splitPaneClosed;
        controls::ListBox::SelectionChanged_revoker m_tabsSelectionChanged;
        controls::ListView::ItemClick_revoker m_pagesItemClick;
        controls::ListView::ContainerContentChanging_revoker m_pagesContainerContentChanging;
        controls::TreeView::ItemInvoked_revoker m_treeItemInvoked;
        std::weak_ptr<PdfDocumentSession> m_session;
        std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
        std::shared_ptr<std::atomic<bool>> m_cancel;
        bool m_open{};
        bool m_fullscreen{};
        int m_selectedTab{};
        std::optional<size_t> m_selectedEntry;
        bool m_hasDocument{};
        bool m_navigating{};
        struct Destination { int page; std::optional<size_t> entry; };
        std::optional<Destination> m_pendingNavigation;
        int m_page{}, m_rotation{};
        bool m_busy{};
        std::map<int, winrt::Microsoft::UI::Xaml::UIElement> m_frames;
        std::map<int, controls::Image> m_waiting;
        urpdf::BitmapLru<imaging::WriteableBitmap> m_cache{ 12 * 1024 * 1024 };
        std::shared_ptr<std::vector<urpdf::OutlineEntry> const> m_outline;
        using OutlineNodes = std::vector<controls::TreeViewNode>;
        OutlineNodes m_nodes;
        std::map<std::uint64_t, OutlineNodes> m_savedNodes;
    };
}
