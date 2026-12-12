#include "CppUnitTest.h"
#include "Core/ZoomScale.h"

#include <cstddef>
#include <limits>
#include <optional>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace urPDFTests
{
    namespace
    {
        using urpdf::PageSize;

        constexpr double DipPerPoint = 96.0 / 72.0;
        constexpr double NaN = std::numeric_limits<double>::quiet_NaN();
        constexpr double Infinity = std::numeric_limits<double>::infinity();

        PageSize FromPoints(double width, double height)
        {
            return { width * DipPerPoint, height * DipPerPoint };
        }

        // 914 mm x 20 m plotter roll.
        PageSize RollPage()
        {
            return FromPoints(2590.87, 56692.91);
        }

        void Near(double expected, double actual, wchar_t const* message)
        {
            Assert::AreEqual(expected, actual, 1e-9, message);
        }

        void Step(std::optional<double> actual, double expected, wchar_t const* message)
        {
            Assert::IsTrue(actual.has_value(), message);
            Near(expected, *actual, message);
        }
    }

    TEST_CLASS(ZoomScaleTests)
    {
    public:
        TEST_METHOD(PresetsAscendAcrossTheZoomRange)
        {
            Near(urpdf::MinZoomFactor, urpdf::ZoomPresets.front(), L"First preset is the minimum zoom");
            Near(urpdf::MaxEffectiveZoom, urpdf::ZoomPresets.back(), L"Last preset is the maximum zoom");
            for (std::size_t i = 1; i < urpdf::ZoomPresets.size(); ++i)
            {
                Assert::IsTrue(urpdf::ZoomPresets[i - 1] < urpdf::ZoomPresets[i], L"Presets ascend");
            }
        }

        TEST_METHOD(ZoomInStepsToNextPreset)
        {
            Step(urpdf::NextZoomIn(1.0), 1.25, L"From a preset");
            Step(urpdf::NextZoomIn(0.9), 1.0, L"Between presets");
            Step(urpdf::NextZoomIn(0.1), 0.25, L"From the minimum");
            Step(urpdf::NextZoomIn(8.0), 10.0, L"To the maximum");
            Step(urpdf::NextZoomIn(0.05), 0.1, L"Below the range");
        }

        TEST_METHOD(ZoomOutStepsToPreviousPreset)
        {
            Step(urpdf::NextZoomOut(1.0), 0.75, L"From a preset");
            Step(urpdf::NextZoomOut(1.1), 1.0, L"Between presets");
            Step(urpdf::NextZoomOut(10.0), 8.0, L"From the maximum");
            Step(urpdf::NextZoomOut(0.25), 0.1, L"To the minimum");
            Step(urpdf::NextZoomOut(15.0), 10.0, L"Above the range");
        }

        TEST_METHOD(ZoomStepsStopAtRangeBounds)
        {
            Assert::IsFalse(urpdf::NextZoomIn(urpdf::MaxEffectiveZoom).has_value(), L"At the maximum");
            Assert::IsFalse(urpdf::NextZoomIn(12.0).has_value(), L"Above the maximum");
            Assert::IsFalse(urpdf::NextZoomOut(urpdf::MinZoomFactor).has_value(), L"At the minimum");
            Assert::IsFalse(urpdf::NextZoomOut(0.05).has_value(), L"Below the minimum");
        }

        TEST_METHOD(ZoomStepsLeavePresetsAfterFloatRoundTrips)
        {
            for (double base : { 1.0, 0.37, 0.0079 })
            {
                for (std::size_t i = 0; i < urpdf::ZoomPresets.size(); ++i)
                {
                    const double preset = urpdf::ZoomPresets[i];
                    const float zoomFactor = static_cast<float>(urpdf::ZoomFactorForEffectiveZoom(base, preset));
                    const double applied = urpdf::EffectiveZoom(base, zoomFactor);
                    if (i + 1 < urpdf::ZoomPresets.size())
                    {
                        Step(urpdf::NextZoomIn(applied), urpdf::ZoomPresets[i + 1], L"Zoom in leaves the applied preset");
                    }
                    if (i > 0)
                    {
                        Step(urpdf::NextZoomOut(applied), urpdf::ZoomPresets[i - 1], L"Zoom out leaves the applied preset");
                    }
                }
            }
        }

        TEST_METHOD(ZoomStepsRejectInvalidZoom)
        {
            for (double zoom : { 0.0, -1.0, NaN, Infinity })
            {
                Assert::IsFalse(urpdf::NextZoomIn(zoom).has_value(), L"Zoom in");
                Assert::IsFalse(urpdf::NextZoomOut(zoom).has_value(), L"Zoom out");
            }
        }

        TEST_METHOD(StandardSheetsKeepBaseLayoutScale)
        {
            Near(1.0, urpdf::CalculateBaseLayoutScale({ FromPoints(595, 842) }), L"A4");
            Near(1.0, urpdf::CalculateBaseLayoutScale({ FromPoints(2384, 3370) }), L"A0");
            Near(1.0, urpdf::CalculateBaseLayoutScale({ FromPoints(3370, 2384) }), L"Landscape A0");
            Near(1.0, urpdf::CalculateBaseLayoutScale({ FromPoints(2592, 3456) }), L"ARCH E");
            Near(1.0, urpdf::CalculateBaseLayoutScale({ { urpdf::MaxUnscaledPageDip, 100 } }), L"At the threshold");
        }

        TEST_METHOD(OversizedSheetsFitAtMinimumZoomFactor)
        {
            const PageSize roll = RollPage();
            const double base = urpdf::CalculateBaseLayoutScale({ roll });
            Assert::IsTrue(base < 1.0, L"Roll is scaled down");
            Near(urpdf::MaxUnscaledPageDip, roll.height * base, L"Longest edge in scaled layout");
            Near(600.0, roll.height * urpdf::EffectiveZoom(base, urpdf::MinZoomFactor), L"Longest edge at minimum zoom");

            const double twoA0 = urpdf::CalculateBaseLayoutScale({ FromPoints(3370, 4768) });
            Assert::IsTrue(twoA0 < 1.0 && twoA0 > 0.9, L"2A0 is scaled down slightly");
        }

        TEST_METHOD(BaseLayoutScaleUsesLongestEdgeOfAnyPage)
        {
            const PageSize roll = RollPage();
            const double expected = urpdf::CalculateBaseLayoutScale({ roll });
            Near(expected, urpdf::CalculateBaseLayoutScale({ { roll.height, roll.width } }), L"Rotated roll");
            Near(expected, urpdf::CalculateBaseLayoutScale({ FromPoints(595, 842), roll, FromPoints(2384, 3370) }),
                L"Mixed document");
        }

        TEST_METHOD(BaseLayoutScaleIgnoresInvalidPageSizes)
        {
            Near(1.0, urpdf::CalculateBaseLayoutScale({}), L"No pages");
            Near(1.0, urpdf::CalculateBaseLayoutScale({ { 0, 90000 }, { 90000, -1 }, { NaN, 90000 },
                { Infinity, 100 }, FromPoints(595, 842) }), L"Only A4 is valid");
        }

        TEST_METHOD(ZoomFactorConvertsToAndFromEffectiveZoom)
        {
            Near(1.0, urpdf::EffectiveZoom(1.0, 1.0), L"Unscaled layout");
            Near(0.5, urpdf::EffectiveZoom(0.25, 2.0), L"Scaled layout");
            Near(2.0, urpdf::ZoomFactorForEffectiveZoom(0.25, 0.5), L"Inverse");
            Near(4.0, urpdf::ZoomFactorForEffectiveZoom(0.25, 1.0), L"100% on scaled layout");
            Near(10.0, urpdf::MaxZoomFactorForBase(1.0), L"Unscaled maximum");
            Near(40.0, urpdf::MaxZoomFactorForBase(0.25), L"Scaled maximum");
        }

        TEST_METHOD(ZoomConversionsRejectInvalidInput)
        {
            for (double invalid : { 0.0, -1.0, NaN, Infinity })
            {
                Near(0.0, urpdf::EffectiveZoom(invalid, 1.0), L"Invalid base");
                Near(0.0, urpdf::EffectiveZoom(1.0, invalid), L"Invalid zoom factor");
                Near(0.0, urpdf::ZoomFactorForEffectiveZoom(invalid, 1.0), L"Invalid base");
                Near(0.0, urpdf::ZoomFactorForEffectiveZoom(1.0, invalid), L"Invalid effective zoom");
                Near(0.0, urpdf::MaxZoomFactorForBase(invalid), L"Invalid base");
            }
            Near(0.0, urpdf::ZoomFactorForEffectiveZoom(1e-320, 1e300), L"Overflow");
        }
    };
}
