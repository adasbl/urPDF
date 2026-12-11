// Corresponding
#include "BackdropAvailability.h"

namespace urpdf
{
    BackdropAvailability EvaluateBackdropAvailability(BackdropCapabilities const& capabilities) noexcept
    {
        if (!capabilities.micaSupported)
        {
            return BackdropAvailability::UnsupportedBySystem;
        }
        if (!capabilities.advancedEffectsEnabled)
        {
            return BackdropAvailability::DisabledInWindowsSettings;
        }
        return BackdropAvailability::Available;
    }

    Backdrop ResolveEffectiveBackdrop(Backdrop requested, BackdropCapabilities const& capabilities) noexcept
    {
        if (EvaluateBackdropAvailability(capabilities) != BackdropAvailability::Available)
        {
            return Backdrop::None;
        }

        switch (requested)
        {
        case Backdrop::Mica:
        case Backdrop::MicaAlt:
            return requested;
        case Backdrop::None:
        default:
            return Backdrop::None;
        }
    }

    ResolvedBackdrop ResolveBackdrop(Backdrop requested, BackdropCapabilities const& capabilities) noexcept
    {
        const BackdropAvailability availability = EvaluateBackdropAvailability(capabilities);
        const Backdrop effectiveBackdrop = ResolveEffectiveBackdrop(requested, capabilities);
        const bool selectorEnabled = availability == BackdropAvailability::Available;
        const bool useSolidBackground = effectiveBackdrop == Backdrop::None;

        return ResolvedBackdrop{
            .availability = availability,
            .effectiveBackdrop = effectiveBackdrop,
            .selectorEnabled = selectorEnabled,
            .useSolidBackground = useSolidBackground
        };
    }

    std::wstring_view BackdropDescriptionFor(BackdropAvailability availability) noexcept
    {
        switch (availability)
        {
        case BackdropAvailability::UnsupportedBySystem:
            return L"Unsupported by system";
        case BackdropAvailability::DisabledInWindowsSettings:
            return L"Transparency effects are disabled in Windows Settings";
        case BackdropAvailability::Available:
        default:
            return L"Choose the window backdrop material";
        }
    }
}
