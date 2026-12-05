#include "DocumentContextMenu.h"

#include <algorithm>
#include <cwctype>

namespace urpdf
{
    namespace
    {
        constexpr std::size_t maxFindSelectionLength = 32;

        bool IsValidPage(int page, int pageCount) noexcept
        {
            return page >= 0 && page < pageCount;
        }

        bool IsMenuWhitespace(wchar_t ch) noexcept
        {
            return std::iswspace(ch) || ch == L'\u00A0';
        }

        bool IsHighSurrogate(wchar_t ch) noexcept
        {
            return ch >= 0xD800 && ch <= 0xDBFF;
        }
    }

    bool DocumentContextMenuItems::IsSectionVisible(DocumentContextMenuSection section) const noexcept
    {
        switch (section)
        {
        case DocumentContextMenuSection::image: return copyImage || saveImageAs;
        case DocumentContextMenuSection::link: return openLink || copyLinkAddress || goToPage;
        case DocumentContextMenuSection::text: return copy || findSelection || selectAll;
        case DocumentContextMenuSection::page: return copyPageText || copyPageAsImage || savePageAsImage;
        case DocumentContextMenuSection::view: return findInDocument || zoom || rotate || bookView;
        case DocumentContextMenuSection::file: return print || showInFileExplorer || copyFilePath;
        }
        return false;
    }

    bool DocumentContextMenuItems::HasSeparatorBefore(DocumentContextMenuSection section) const noexcept
    {
        if (!IsSectionVisible(section)) { return false; }
        for (std::size_t i = 0; i < static_cast<std::size_t>(section); ++i)
        {
            if (IsSectionVisible(static_cast<DocumentContextMenuSection>(i))) { return true; }
        }
        return false;
    }

    bool DocumentContextMenuItems::IsEmpty() const noexcept
    {
        for (std::size_t i = 0; i < kDocumentContextMenuSectionCount; ++i)
        {
            if (IsSectionVisible(static_cast<DocumentContextMenuSection>(i))) { return false; }
        }
        return true;
    }

    DocumentContextMenuItems DocumentContextMenuItemsFor(DocumentContextMenuContext const& context) noexcept
    {
        DocumentContextMenuItems items;
        if (context.pageCount <= 0) { return items; }

        items.copyImage = context.hasImage;
        items.saveImageAs = context.hasImage;

        if (const auto* link = context.link)
        {
            if (link->kind == PageLinkKind::external && !link->uri.empty())
            {
                items.openLink = true;
                items.copyLinkAddress = true;
            }
            else if (link->kind == PageLinkKind::internal)
            {
                items.goToPage = IsValidPage(link->targetPageIndex, context.pageCount);
            }
        }

        items.copy = context.hasTextSelection;
        items.findSelection = context.hasTextSelection;
        items.selectAll = true;

        const bool hasPage = context.page && IsValidPage(*context.page, context.pageCount);
        items.copyPageText = hasPage;
        items.copyPageAsImage = hasPage;
        items.savePageAsImage = hasPage;

        items.findInDocument = !context.hasTextSelection;
        items.zoom = true;
        items.rotate = true;
        items.bookView = true;

        items.print = true;
        items.showInFileExplorer = context.hasFilePath;
        items.copyFilePath = context.hasFilePath;
        return items;
    }

    std::wstring FindSelectionMenuText(std::wstring_view selection)
    {
        std::wstring collapsed;
        collapsed.reserve((std::min)(selection.size(), maxFindSelectionLength + 1));
        bool pendingSpace = false;
        bool truncated = false;
        for (wchar_t ch : selection)
        {
            if (IsMenuWhitespace(ch))
            {
                pendingSpace = !collapsed.empty();
                continue;
            }
            const auto needed = pendingSpace ? std::size_t(2) : std::size_t(1);
            if (collapsed.size() + needed > maxFindSelectionLength)
            {
                truncated = true;
                break;
            }
            if (pendingSpace) { collapsed.push_back(L' '); }
            pendingSpace = false;
            collapsed.push_back(ch);
        }

        if (collapsed.empty()) { return {}; }
        if (truncated)
        {
            if (IsHighSurrogate(collapsed.back())) { collapsed.pop_back(); }
            while (!collapsed.empty() && collapsed.back() == L' ') { collapsed.pop_back(); }
            collapsed.push_back(L'\u2026');
        }
        return L"Find \"" + collapsed + L"\" in document";
    }
}
