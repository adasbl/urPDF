#include "CppUnitTest.h"
#include "Core/DocumentContextMenu.h"

#include <optional>
#include <string>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        using Section = urpdf::DocumentContextMenuSection;

        urpdf::DocumentContextMenuContext PageContext()
        {
            urpdf::DocumentContextMenuContext context;
            context.pageCount = 3;
            context.page = 1;
            context.hasFilePath = true;
            return context;
        }
    }

    TEST_CLASS(DocumentContextMenuTests)
    {
    public:
        TEST_METHOD(EmptyDocumentShowsNoItems)
        {
            urpdf::DocumentContextMenuContext context;
            context.page = 0;
            context.hasTextSelection = true;
            context.hasImage = true;
            const auto items = urpdf::DocumentContextMenuItemsFor(context);
            Assert::IsTrue(items.IsEmpty());
            Assert::IsFalse(items.HasSeparatorBefore(Section::file));
        }

        TEST_METHOD(PlainPageShowsPageViewAndFileSections)
        {
            const auto items = urpdf::DocumentContextMenuItemsFor(PageContext());
            Assert::IsFalse(items.IsSectionVisible(Section::image));
            Assert::IsFalse(items.IsSectionVisible(Section::link));
            Assert::IsTrue(items.selectAll);
            Assert::IsFalse(items.copy);
            Assert::IsFalse(items.findSelection);
            Assert::IsTrue(items.copyPageText && items.copyPageAsImage && items.savePageAsImage);
            Assert::IsTrue(items.findInDocument && items.zoom && items.rotate && items.bookView);
            Assert::IsTrue(items.print && items.showInFileExplorer && items.copyFilePath);
        }

        TEST_METHOD(SelectionReplacesFindInDocumentWithCopyAndFindSelection)
        {
            auto context = PageContext();
            context.hasTextSelection = true;
            const auto items = urpdf::DocumentContextMenuItemsFor(context);
            Assert::IsTrue(items.copy);
            Assert::IsTrue(items.findSelection);
            Assert::IsTrue(items.selectAll);
            Assert::IsFalse(items.findInDocument);
            Assert::IsTrue(items.IsSectionVisible(Section::view));
        }

        TEST_METHOD(PageActionsNeedAPageInsideTheDocument)
        {
            for (auto page : { std::optional<int>{}, std::optional<int>{ -1 }, std::optional<int>{ 3 } })
            {
                auto context = PageContext();
                context.page = page;
                const auto items = urpdf::DocumentContextMenuItemsFor(context);
                Assert::IsFalse(items.IsSectionVisible(Section::page));
                Assert::IsTrue(items.IsSectionVisible(Section::view));
                Assert::IsTrue(items.IsSectionVisible(Section::file));
            }
        }

        TEST_METHOD(ImageSectionFollowsTheImageTarget)
        {
            auto context = PageContext();
            context.hasImage = true;
            const auto items = urpdf::DocumentContextMenuItemsFor(context);
            Assert::IsTrue(items.copyImage && items.saveImageAs);
            Assert::IsFalse(items.HasSeparatorBefore(Section::image));
            Assert::IsTrue(items.HasSeparatorBefore(Section::text));
        }

        TEST_METHOD(ExternalLinkShowsOpenAndCopyAddress)
        {
            const urpdf::PageLink link{ { 0, 0, 10, 10 }, urpdf::PageLinkKind::external, "https://example.com" };
            auto context = PageContext();
            context.link = &link;
            const auto items = urpdf::DocumentContextMenuItemsFor(context);
            Assert::IsTrue(items.openLink && items.copyLinkAddress);
            Assert::IsFalse(items.goToPage);

            const urpdf::PageLink empty{ { 0, 0, 10, 10 }, urpdf::PageLinkKind::external, "" };
            context.link = &empty;
            Assert::IsFalse(urpdf::DocumentContextMenuItemsFor(context).IsSectionVisible(Section::link));
        }

        TEST_METHOD(InternalLinkShowsGoToPageOnlyForPagesInTheDocument)
        {
            auto context = PageContext();
            for (int target : { 0, 2 })
            {
                const urpdf::PageLink link{ { 0, 0, 10, 10 }, urpdf::PageLinkKind::internal, "#page", target };
                context.link = &link;
                const auto items = urpdf::DocumentContextMenuItemsFor(context);
                Assert::IsTrue(items.goToPage);
                Assert::IsFalse(items.openLink || items.copyLinkAddress);
            }
            for (int target : { -1, 3 })
            {
                const urpdf::PageLink link{ { 0, 0, 10, 10 }, urpdf::PageLinkKind::internal, "#page", target };
                context.link = &link;
                Assert::IsFalse(urpdf::DocumentContextMenuItemsFor(context).IsSectionVisible(Section::link));
            }
        }

        TEST_METHOD(FileLocationItemsNeedAFilePath)
        {
            auto context = PageContext();
            context.hasFilePath = false;
            const auto items = urpdf::DocumentContextMenuItemsFor(context);
            Assert::IsTrue(items.print);
            Assert::IsFalse(items.showInFileExplorer || items.copyFilePath);
        }

        TEST_METHOD(SeparatorsAppearOnlyBetweenVisibleSections)
        {
            const urpdf::PageLink link{ { 0, 0, 10, 10 }, urpdf::PageLinkKind::external, "https://example.com" };
            auto context = PageContext();
            context.link = &link;
            context.page.reset();
            const auto items = urpdf::DocumentContextMenuItemsFor(context);

            Assert::IsFalse(items.HasSeparatorBefore(Section::image));
            Assert::IsFalse(items.HasSeparatorBefore(Section::link));
            Assert::IsTrue(items.HasSeparatorBefore(Section::text));
            Assert::IsFalse(items.HasSeparatorBefore(Section::page));
            Assert::IsTrue(items.HasSeparatorBefore(Section::view));
            Assert::IsTrue(items.HasSeparatorBefore(Section::file));
        }

        TEST_METHOD(FindSelectionQueryKeepsTheWholeSelectionOnOneLine)
        {
            const std::wstring longWord(100, L'a');
            Assert::AreEqual((L"first line second " + longWord).c_str(),
                urpdf::FindSelectionQuery(L"\r\n first line\r\n\r\nsecond\t" + longWord + L" ").c_str());
            Assert::IsTrue(urpdf::FindSelectionQuery(L" \u00A0\r\n").empty());
        }

        TEST_METHOD(FindSelectionTextCollapsesWhitespace)
        {
            Assert::AreEqual(L"Find \"hello world\" in document",
                urpdf::FindSelectionMenuText(L"  hello\r\n\t world\u00A0 ").c_str());
            Assert::IsTrue(urpdf::FindSelectionMenuText(L"").empty());
            Assert::IsTrue(urpdf::FindSelectionMenuText(L" \r\n\t ").empty());
        }

        TEST_METHOD(FindSelectionTextShortensLongSelections)
        {
            const std::wstring exact(32, L'a');
            Assert::AreEqual((L"Find \"" + exact + L"\" in document").c_str(),
                urpdf::FindSelectionMenuText(exact).c_str());
            Assert::AreEqual((L"Find \"" + exact + L"\u2026\" in document").c_str(),
                urpdf::FindSelectionMenuText(exact + L"b").c_str());
            // A space that no longer fits with the next word is not kept before the ellipsis.
            Assert::AreEqual((L"Find \"" + exact + L"\u2026\" in document").c_str(),
                urpdf::FindSelectionMenuText(exact + L" b").c_str());
        }

        TEST_METHOD(FindSelectionTextDoesNotSplitSurrogatePairs)
        {
            const std::wstring prefix(30, L'a');
            const std::wstring selection = prefix + L" \U0001F600";
            Assert::AreEqual((L"Find \"" + prefix + L"\u2026\" in document").c_str(),
                urpdf::FindSelectionMenuText(selection).c_str());
        }
    };
}
