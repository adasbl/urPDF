#include "CppUnitTest.h"
#include "Settings/SettingsBackdropGesture.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    TEST_CLASS(SettingsBackdropGestureTests)
    {
    public:
        TEST_METHOD(BackdropClickDismissesExactlyOnce)
        {
            urpdf::SettingsBackdropGesture gesture;
            Assert::IsTrue(gesture.Press(1, true));
            Assert::IsTrue(gesture.Release(1, true));
            Assert::IsFalse(gesture.Release(1, true));
        }

        TEST_METHOD(DraggingAcrossCardBoundaryNeverDismisses)
        {
            urpdf::SettingsBackdropGesture gesture;
            Assert::IsFalse(gesture.Press(1, false));
            Assert::IsFalse(gesture.Release(1, true));
            Assert::IsTrue(gesture.Press(1, true));
            Assert::IsFalse(gesture.Release(1, false));
            Assert::IsFalse(gesture.Release(1, true));
        }

        TEST_METHOD(AnotherPointerCannotReplaceCancelOrFinishGesture)
        {
            urpdf::SettingsBackdropGesture gesture;
            Assert::IsTrue(gesture.Press(1, true));
            Assert::IsFalse(gesture.Press(2, true));
            gesture.Cancel(2);
            Assert::IsFalse(gesture.Release(2, true));
            Assert::IsTrue(gesture.Release(1, true));
        }

        TEST_METHOD(CancellationAndResetDiscardPendingRelease)
        {
            urpdf::SettingsBackdropGesture gesture;
            Assert::IsTrue(gesture.Press(1, true));
            gesture.Cancel(1);
            Assert::IsFalse(gesture.Release(1, true));
            Assert::IsTrue(gesture.Press(1, true));
            gesture.Reset();
            Assert::IsFalse(gesture.Release(1, true));
        }
    };
}
