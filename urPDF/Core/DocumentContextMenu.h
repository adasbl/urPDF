#pragma once

#include "PageLinks.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace urpdf
{
    // Menu order, top to bottom. Separators appear only between visible sections.
    enum class DocumentContextMenuSection : std::size_t { image, link, text, page, view, file };
    inline constexpr std::size_t kDocumentContextMenuSectionCount = 6;

    struct DocumentContextMenuContext
    {
        int pageCount{ 0 };
        // Page under the pointer; nullopt between pages or when no page can be resolved.
        std::optional<int> page;
        bool hasTextSelection{ false };
        bool hasImage{ false };
        PageLink const* link{ nullptr };
        bool hasFilePath{ false };
    };

    struct DocumentContextMenuItems
    {
        bool copyImage{ false };
        bool saveImageAs{ false };

        bool openLink{ false };
        bool copyLinkAddress{ false };
        bool goToPage{ false };

        bool copy{ false };
        bool findSelection{ false };
        bool selectAll{ false };

        bool copyPageText{ false };
        bool copyPageAsImage{ false };
        bool savePageAsImage{ false };

        bool findInDocument{ false };
        bool zoom{ false };
        bool rotate{ false };
        bool bookView{ false };

        bool print{ false };
        bool showInFileExplorer{ false };
        bool copyFilePath{ false };

        bool IsSectionVisible(DocumentContextMenuSection section) const noexcept;
        bool HasSeparatorBefore(DocumentContextMenuSection section) const noexcept;
        bool IsEmpty() const noexcept;
    };

    DocumentContextMenuItems DocumentContextMenuItemsFor(DocumentContextMenuContext const& context) noexcept;

    // Search query for the selection, on one line with whitespace collapsed to single spaces.
    std::wstring FindSelectionQuery(std::wstring_view selection);

    // Label for searching the selection: the query, shortened with an ellipsis when long.
    // Empty when the selection has no visible text.
    std::wstring FindSelectionMenuText(std::wstring_view selection);
}
