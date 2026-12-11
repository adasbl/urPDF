#pragma once

// Project
#include "AppSettings.h"

// Standard C++
#include <string_view>

namespace urpdf
{
    struct BackdropCapabilities
    {
        bool micaSupported{ false };
        bool advancedEffectsEnabled{ false };

        bool operator==(BackdropCapabilities const&) const = default;
    };

    enum class BackdropAvailability
    {
        Available,
        UnsupportedBySystem,
        DisabledInWindowsSettings
    };

    struct ResolvedBackdrop
    {
        BackdropAvailability availability{ BackdropAvailability::UnsupportedBySystem };
        Backdrop effectiveBackdrop{ Backdrop::None };
        bool selectorEnabled{ false };
        bool useSolidBackground{ true };

        bool operator==(ResolvedBackdrop const&) const = default;
    };

    BackdropAvailability EvaluateBackdropAvailability(BackdropCapabilities const& capabilities) noexcept;
    Backdrop ResolveEffectiveBackdrop(Backdrop requested, BackdropCapabilities const& capabilities) noexcept;
    ResolvedBackdrop ResolveBackdrop(Backdrop requested, BackdropCapabilities const& capabilities) noexcept;
    std::wstring_view BackdropDescriptionFor(BackdropAvailability availability) noexcept;
}
