#include "CppUnitTest.h"
#include "Settings/BackdropAvailability.h"

#include <array>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    TEST_CLASS(BackdropAvailabilityTests)
    {
    public:
        TEST_METHOD(EvaluateAvailabilityReportsUnsupportedWhenMicaIsNotSupported)
        {
            Assert::IsTrue(
                urpdf::EvaluateBackdropAvailability({ .micaSupported = false, .advancedEffectsEnabled = false })
                == urpdf::BackdropAvailability::UnsupportedBySystem);
            Assert::IsTrue(
                urpdf::EvaluateBackdropAvailability({ .micaSupported = false, .advancedEffectsEnabled = true })
                == urpdf::BackdropAvailability::UnsupportedBySystem);
        }

        TEST_METHOD(EvaluateAvailabilityReportsDisabledWhenWindowsTransparencyIsOff)
        {
            Assert::IsTrue(
                urpdf::EvaluateBackdropAvailability({ .micaSupported = true, .advancedEffectsEnabled = false })
                == urpdf::BackdropAvailability::DisabledInWindowsSettings);
        }

        TEST_METHOD(EvaluateAvailabilityReportsAvailableWhenMicaAndTransparencyAreEnabled)
        {
            Assert::IsTrue(
                urpdf::EvaluateBackdropAvailability({ .micaSupported = true, .advancedEffectsEnabled = true })
                == urpdf::BackdropAvailability::Available);
        }

        TEST_METHOD(ResolveBackdropFallsBackToNoneAndDisablesSelectorWhenUnsupported)
        {
            constexpr urpdf::BackdropCapabilities unsupported{ .micaSupported = false, .advancedEffectsEnabled = true };
            constexpr std::array<urpdf::Backdrop, 3> requestedValues{
                urpdf::Backdrop::None,
                urpdf::Backdrop::Mica,
                urpdf::Backdrop::MicaAlt
            };

            for (const auto requested : requestedValues)
            {
                const auto resolved = urpdf::ResolveBackdrop(requested, unsupported);
                Assert::IsTrue(resolved.availability == urpdf::BackdropAvailability::UnsupportedBySystem);
                Assert::IsTrue(resolved.effectiveBackdrop == urpdf::Backdrop::None);
                Assert::IsFalse(resolved.selectorEnabled);
                Assert::IsTrue(resolved.useSolidBackground);
            }
        }

        TEST_METHOD(ResolveBackdropFallsBackToNoneAndDisablesSelectorWhenWindowsTransparencyIsOff)
        {
            constexpr urpdf::BackdropCapabilities disabled{ .micaSupported = true, .advancedEffectsEnabled = false };
            constexpr std::array<urpdf::Backdrop, 3> requestedValues{
                urpdf::Backdrop::None,
                urpdf::Backdrop::Mica,
                urpdf::Backdrop::MicaAlt
            };

            for (const auto requested : requestedValues)
            {
                const auto resolved = urpdf::ResolveBackdrop(requested, disabled);
                Assert::IsTrue(resolved.availability == urpdf::BackdropAvailability::DisabledInWindowsSettings);
                Assert::IsTrue(resolved.effectiveBackdrop == urpdf::Backdrop::None);
                Assert::IsFalse(resolved.selectorEnabled);
                Assert::IsTrue(resolved.useSolidBackground);
            }
        }

        TEST_METHOD(ResolveBackdropPreservesSavedPreferenceWhenAvailable)
        {
            constexpr urpdf::BackdropCapabilities available{ .micaSupported = true, .advancedEffectsEnabled = true };

            const auto none = urpdf::ResolveBackdrop(urpdf::Backdrop::None, available);
            Assert::IsTrue(none.availability == urpdf::BackdropAvailability::Available);
            Assert::IsTrue(none.effectiveBackdrop == urpdf::Backdrop::None);
            Assert::IsTrue(none.selectorEnabled);
            Assert::IsTrue(none.useSolidBackground);

            const auto mica = urpdf::ResolveBackdrop(urpdf::Backdrop::Mica, available);
            Assert::IsTrue(mica.availability == urpdf::BackdropAvailability::Available);
            Assert::IsTrue(mica.effectiveBackdrop == urpdf::Backdrop::Mica);
            Assert::IsTrue(mica.selectorEnabled);
            Assert::IsFalse(mica.useSolidBackground);

            const auto micaAlt = urpdf::ResolveBackdrop(urpdf::Backdrop::MicaAlt, available);
            Assert::IsTrue(micaAlt.availability == urpdf::BackdropAvailability::Available);
            Assert::IsTrue(micaAlt.effectiveBackdrop == urpdf::Backdrop::MicaAlt);
            Assert::IsTrue(micaAlt.selectorEnabled);
            Assert::IsFalse(micaAlt.useSolidBackground);
        }

        TEST_METHOD(ResolveBackdropRestoresSavedMicaAfterWindowsTransparencyIsReenabled)
        {
            constexpr auto savedPreference = urpdf::Backdrop::MicaAlt;

            const auto whileDisabled = urpdf::ResolveBackdrop(
                savedPreference,
                { .micaSupported = true, .advancedEffectsEnabled = false });
            Assert::IsTrue(whileDisabled.effectiveBackdrop == urpdf::Backdrop::None);
            Assert::IsFalse(whileDisabled.selectorEnabled);
            Assert::IsTrue(whileDisabled.useSolidBackground);

            const auto afterReenabled = urpdf::ResolveBackdrop(
                savedPreference,
                { .micaSupported = true, .advancedEffectsEnabled = true });
            Assert::IsTrue(afterReenabled.effectiveBackdrop == savedPreference);
            Assert::IsTrue(afterReenabled.selectorEnabled);
            Assert::IsFalse(afterReenabled.useSolidBackground);
        }

        TEST_METHOD(BackdropDescriptionsExplainEachAvailabilityState)
        {
            const auto available = urpdf::BackdropDescriptionFor(urpdf::BackdropAvailability::Available);
            const auto unsupported = urpdf::BackdropDescriptionFor(urpdf::BackdropAvailability::UnsupportedBySystem);
            const auto disabled = urpdf::BackdropDescriptionFor(urpdf::BackdropAvailability::DisabledInWindowsSettings);

            Assert::IsFalse(available.empty());
            Assert::IsFalse(unsupported.empty());
            Assert::IsFalse(disabled.empty());
            Assert::IsTrue(available != unsupported);
            Assert::IsTrue(available != disabled);
            Assert::IsTrue(unsupported != disabled);
        }
    };
}
