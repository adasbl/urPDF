#include "CppUnitTest.h"
#include "Settings/WindowPlacement.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        void AssertBounds(std::optional<RECT> const& actual, RECT const& expected)
        {
            Assert::IsTrue(actual.has_value());
            Assert::IsTrue(EqualRect(&*actual, &expected) != FALSE);
        }
    }

    TEST_CLASS(WindowPlacementTests)
    {
    public:
        TEST_METHOD(TearOutKeepsRestoreSizeAndTabUnderCursor)
        {
            // Restore coordinates can be workspace-relative; only their size is used.
            AssertBounds(urpdf::ResolveTabTearOutPlacement(
                { -1800, 80, -900, 680 }, { 0, 0, 1920, 1040 }, { 500, 300 }, { 140, 20 }),
                { 360, 280, 1260, 880 });
        }

        TEST_METHOD(TearOutKeepsNormalSizeAtEveryScreenEdge)
        {
            const RECT normal{ 100, 100, 1000, 700 };
            const RECT work{ 0, 40, 1920, 1040 };
            AssertBounds(urpdf::ResolveTabTearOutPlacement(normal, work, { 0, 40 }, { 140, 20 }),
                { 0, 40, 900, 640 });
            AssertBounds(urpdf::ResolveTabTearOutPlacement(normal, work, { 1919, 40 }, { 140, 20 }),
                { 1020, 40, 1920, 640 });
            AssertBounds(urpdf::ResolveTabTearOutPlacement(normal, work, { 0, 1039 }, { 140, 20 }),
                { 0, 440, 900, 1040 });
            AssertBounds(urpdf::ResolveTabTearOutPlacement(normal, work, { 1919, 1039 }, { 140, 20 }),
                { 1020, 440, 1920, 1040 });
        }

        TEST_METHOD(TearOutFitsSmallerMonitorWithNegativeCoordinatesAndTaskbar)
        {
            AssertBounds(urpdf::ResolveTabTearOutPlacement(
                { 100, 100, 1600, 1000 }, { -1280, -760, 0, 0 }, { -10, -10 }, { 140, 20 }),
                { -960, -570, 0, 0 });
        }

        TEST_METHOD(TearOutShrinksOnlyTheDimensionThatExceedsWorkArea)
        {
            AssertBounds(urpdf::ResolveTabTearOutPlacement(
                { 0, 0, 1500, 500 }, { -1280, 40, 0, 1000 }, { -500, 200 }, { 100, 20 }),
                { -1280, 180, 0, 680 });
            AssertBounds(urpdf::ResolveTabTearOutPlacement(
                { 0, 0, 500, 1500 }, { 1920, 0, 3200, 960 }, { 2500, 500 }, { 100, 20 }),
                { 2400, 0, 2900, 960 });
        }

        TEST_METHOD(TearOutWithoutValidRestoreSizeUsesThreeQuartersOfWorkArea)
        {
            const RECT invalidBounds[] = {
                {}, { 0, 0, 0, 600 }, { 0, 0, 900, 0 },
                { 100, 100, 0, 700 }, { 100, 100, 1000, 0 }
            };
            for (auto bounds : invalidBounds)
            {
                AssertBounds(urpdf::ResolveTabTearOutPlacement(
                    bounds, { 0, 40, 1920, 1080 }, { 100, 100 }, { 40, 20 }),
                    { 60, 80, 1500, 860 });
            }
        }

        TEST_METHOD(TearOutWithWorkAreaSizedRestoreBoundsUsesFallback)
        {
            for (auto bounds : { RECT{ 0, 0, 1920, 1040 }, RECT{ -8, -8, 1928, 1088 } })
            {
                AssertBounds(urpdf::ResolveTabTearOutPlacement(
                    bounds, { 0, 40, 1920, 1080 }, { 100, 100 }, { 40, 20 }),
                    { 60, 80, 1500, 860 });
            }
        }

        TEST_METHOD(TearOutClampsDragOffsetToResizedWindow)
        {
            AssertBounds(urpdf::ResolveTabTearOutPlacement(
                { 0, 0, 1500, 500 }, { 0, 0, 1000, 1000 }, { 999, 600 }, { 1400, 700 }),
                { 0, 101, 1000, 601 });
            AssertBounds(urpdf::ResolveTabTearOutPlacement(
                { 0, 0, 400, 300 }, { 0, 0, 1000, 1000 }, { 200, 200 }, { -50, -20 }),
                { 200, 200, 600, 500 });
        }

        TEST_METHOD(TearOutRejectsInvalidWorkArea)
        {
            const RECT invalidWorkAreas[] = {
                {}, { 0, 0, 0, 1000 }, { 0, 0, 1000, 0 }, { 1000, 0, 0, 1000 },
                { (std::numeric_limits<LONG>::min)(), 0, (std::numeric_limits<LONG>::max)(), 1000 }
            };
            for (auto work : invalidWorkAreas)
            {
                Assert::IsFalse(urpdf::ResolveTabTearOutPlacement(
                    { 0, 0, 900, 600 }, work, { 100, 100 }, { 40, 20 }).has_value());
            }
        }

        TEST_METHOD(TearOutFallbackHasPositiveSizeEvenForTinyWorkArea)
        {
            AssertBounds(urpdf::ResolveTabTearOutPlacement({}, { -1, -1, 0, 0 }, {}, {}),
                { -1, -1, 0, 0 });
        }

        TEST_METHOD(TearOutDoesNotOverflowWhenSubtractingCursorOffset)
        {
            const auto minimum = (std::numeric_limits<LONG>::min)();
            AssertBounds(urpdf::ResolveTabTearOutPlacement(
                { 0, 0, 900, 600 }, { minimum, minimum, minimum + 1920, minimum + 1040 },
                { minimum, minimum }, { 140, 20 }),
                { minimum, minimum, minimum + 900, minimum + 600 });
        }

        TEST_METHOD(FullscreenTrackerSkipsWindowCaptureDuringEnterActiveAndExit)
        {
            urpdf::FullscreenWindowTracker tracker;
            Assert::IsTrue(tracker.ShouldCaptureWindowState(false));
            Assert::IsFalse(tracker.ShouldCaptureWindowState(true));

            urpdf::WindowState saved;
            saved.normalSize = urpdf::WindowSize{ 1000, 700 };
            saved.normalPosition = urpdf::WindowPosition{ 120, 80, L"\\\\.\\DISPLAY1" };
            saved.maximized = true;

            tracker.BeginEnter(true);
            Assert::IsFalse(tracker.ShouldCaptureWindowState(false), L"blocks capture during enter transition");
            tracker.CompleteEnter(true);
            Assert::IsTrue(tracker.active);
            Assert::IsFalse(tracker.ShouldCaptureWindowState(true), L"blocks capture while fullscreen");
            Assert::IsFalse(tracker.ShouldCaptureWindowState(false), L"blocks capture until fullscreen completes exit");

            // Simulate fullscreen placement event that would otherwise overwrite normal size/position/maximized.
            WINDOWPLACEMENT fullscreenPlacement{};
            fullscreenPlacement.length = sizeof(fullscreenPlacement);
            fullscreenPlacement.showCmd = SW_SHOWNORMAL;
            fullscreenPlacement.rcNormalPosition = { 0, 0, 1920, 1080 };
            MONITORINFOEXW monitor{};
            monitor.cbSize = sizeof(monitor);
            monitor.rcMonitor = { 0, 0, 1920, 1080 };
            monitor.rcWork = { 0, 0, 1920, 1040 };
            wcscpy_s(monitor.szDevice, L"\\\\.\\DISPLAY1");

            if (tracker.ShouldCaptureWindowState(true))
            {
                urpdf::UpdateWindowStateFromPlacement(saved, fullscreenPlacement);
                urpdf::UpdateWindowPositionFromPlacement(saved, fullscreenPlacement, monitor);
            }
            Assert::AreEqual(1000, saved.normalSize->width);
            Assert::AreEqual(700, saved.normalSize->height);
            Assert::AreEqual(120, saved.normalPosition->x);
            Assert::AreEqual(80, saved.normalPosition->y);
            Assert::IsTrue(saved.maximized);

            Assert::IsTrue(tracker.BeginExit(), L"restores maximized state on exit");
            Assert::IsFalse(tracker.ShouldCaptureWindowState(false), L"blocks capture during exit transition");
            tracker.CompleteExit(false);
            Assert::IsFalse(tracker.active);
            Assert::IsFalse(tracker.restoreMaximizedOnExit);
            Assert::IsTrue(tracker.ShouldCaptureWindowState(false));
        }

        TEST_METHOD(FullscreenTrackerRestoresNormalStateWhenEnteredUnmaximized)
        {
            urpdf::FullscreenWindowTracker tracker;
            tracker.BeginEnter(false);
            tracker.CompleteEnter(true);
            Assert::IsFalse(tracker.BeginExit(), L"does not maximize when entered from normal window");
            tracker.CompleteExit(false);
            Assert::IsFalse(tracker.active);
        }

        TEST_METHOD(FullscreenTrackerSyncsExternalPresenterExitAndEntry)
        {
            urpdf::FullscreenWindowTracker tracker;
            tracker.BeginEnter(true);
            tracker.CompleteEnter(true);

            bool chromeChanged = false;
            Assert::IsFalse(tracker.SyncExternalPresenter(true, chromeChanged));
            Assert::IsFalse(chromeChanged);

            Assert::IsTrue(tracker.SyncExternalPresenter(false, chromeChanged), L"requests maximize restore on external exit");
            Assert::IsTrue(chromeChanged);
            Assert::IsFalse(tracker.active);
            Assert::IsTrue(tracker.ShouldCaptureWindowState(false));

            Assert::IsFalse(tracker.SyncExternalPresenter(true, chromeChanged), L"syncs external fullscreen entry");
            Assert::IsTrue(chromeChanged);
            Assert::IsTrue(tracker.active);
            Assert::IsFalse(tracker.ShouldCaptureWindowState(true));
        }

        TEST_METHOD(FullscreenTrackerResetsIfEnterDidNotSwitchPresenter)
        {
            urpdf::FullscreenWindowTracker tracker;
            tracker.BeginEnter(true);
            tracker.CompleteEnter(false);
            Assert::IsFalse(tracker.active);
            Assert::IsFalse(tracker.transitioning);
            Assert::IsFalse(tracker.restoreMaximizedOnExit);
            Assert::IsTrue(tracker.ShouldCaptureWindowState(false));
        }

        TEST_METHOD(FullscreenExitHintTopMarginUsesDefaultWhenSearchBarHiddenOrClear)
        {
            Assert::AreEqual(16.0, urpdf::ResolveFullscreenExitHintTopMargin(
                1000.0, 260.0, false, 500.0, 58.0));

            // 1920 DIPs: centered banner right edge = 1090, clearance = 12 -> 1102 <= 1434 (no overlap).
            Assert::AreEqual(16.0, urpdf::ResolveFullscreenExitHintTopMargin(
                1920.0, 260.0, true, 1434.0, 58.0));

            // Exact clearance boundary (centered right = 770, +12 = 782 == searchBarLeft) stays at default.
            Assert::AreEqual(16.0, urpdf::ResolveFullscreenExitHintTopMargin(
                1280.0, 260.0, true, 782.0, 58.0));
        }

        TEST_METHOD(FullscreenExitHintTopMarginMovesBelowSearchBarWhenNarrowViewportCollides)
        {
            // 1097 DIPs (e.g. 1920 at 175% DPI): centered right = 678.5, +12 = 690.5 > 611 -> moves below SearchBar.
            Assert::AreEqual(70.0, urpdf::ResolveFullscreenExitHintTopMargin(
                1097.0, 260.0, true, 611.0, 58.0));

            // Invalid/unmeasured inputs fall back safely to default top margin.
            Assert::AreEqual(16.0, urpdf::ResolveFullscreenExitHintTopMargin(
                0.0, 260.0, true, 0.0, 58.0));
            Assert::AreEqual(16.0, urpdf::ResolveFullscreenExitHintTopMargin(
                1000.0, 0.0, true, 500.0, 58.0));
        }

        TEST_METHOD(FullscreenExitHintStateAnimatedLifecycle)
        {
            urpdf::FullscreenExitHintState state;
            Assert::IsFalse(state.IsActive());
            Assert::IsFalse(state.DismissImmediately());

            const auto showGen = state.BeginShow(true);
            Assert::IsTrue(state.IsActive());
            Assert::IsTrue(state.phase == urpdf::FullscreenExitHintState::Phase::Showing);
            Assert::IsFalse(state.CompleteFadeIn(showGen - 1), L"ignores stale fade-in completion");
            Assert::IsTrue(state.CompleteFadeIn(showGen));
            Assert::IsTrue(state.phase == urpdf::FullscreenExitHintState::Phase::Visible);

            const auto hide = state.BeginTimeoutHide(true);
            Assert::IsTrue(hide.changed);
            Assert::IsTrue(hide.shouldAnimate);
            Assert::IsTrue(state.phase == urpdf::FullscreenExitHintState::Phase::Hiding);
            Assert::IsFalse(state.BeginTimeoutHide(true).changed, L"duplicate timeout hide is ignored while hiding");

            Assert::IsFalse(state.CompleteFadeOut(showGen), L"ignores stale fade-out completion");
            Assert::IsTrue(state.CompleteFadeOut(hide.generation));
            Assert::IsFalse(state.IsActive());
            Assert::IsTrue(state.phase == urpdf::FullscreenExitHintState::Phase::Hidden);
        }

        TEST_METHOD(FullscreenExitHintStateRespectsReducedMotion)
        {
            urpdf::FullscreenExitHintState state;
            const auto showGen = state.BeginShow(false);
            Assert::IsTrue(state.IsActive());
            Assert::IsTrue(state.phase == urpdf::FullscreenExitHintState::Phase::Visible);
            Assert::IsFalse(state.CompleteFadeIn(showGen), L"no fade-in phase when animations are disabled");

            const auto hide = state.BeginTimeoutHide(false);
            Assert::IsTrue(hide.changed);
            Assert::IsFalse(hide.shouldAnimate);
            Assert::IsFalse(state.IsActive());
            Assert::IsTrue(state.phase == urpdf::FullscreenExitHintState::Phase::Hidden);
        }

        TEST_METHOD(FullscreenExitHintStateImmediateDismissAndReentryInvalidateStaleCallbacks)
        {
            urpdf::FullscreenExitHintState state;
            const auto firstShow = state.BeginShow(true);
            const auto firstHide = state.BeginTimeoutHide(true);
            Assert::IsTrue(firstHide.changed);
            Assert::IsTrue(firstHide.shouldAnimate);

            // Immediate dismissal (e.g. exit fullscreen or hover exit button) cancels fade-out.
            Assert::IsTrue(state.DismissImmediately());
            Assert::IsFalse(state.IsActive());
            Assert::IsFalse(state.CompleteFadeOut(firstHide.generation), L"stale fade-out ignored after dismiss");

            // Re-entering fullscreen while an old fade-out callback is in flight keeps the new banner active.
            const auto secondShow = state.BeginShow(true);
            Assert::IsTrue(state.IsActive());
            Assert::IsFalse(state.CompleteFadeIn(firstShow));
            Assert::IsFalse(state.CompleteFadeOut(firstHide.generation));
            Assert::IsTrue(state.CompleteFadeIn(secondShow));
            Assert::IsTrue(state.phase == urpdf::FullscreenExitHintState::Phase::Visible);
        }
    };
}
