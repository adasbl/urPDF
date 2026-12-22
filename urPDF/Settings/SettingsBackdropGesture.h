#pragma once

#include <cstdint>
#include <optional>

namespace urpdf
{
    class SettingsBackdropGesture
    {
    public:
        bool Press(std::uint32_t id, bool onBackdrop) noexcept
        {
            if (m_pointerId || !onBackdrop) { return false; }
            m_pointerId = id;
            return true;
        }

        bool Release(std::uint32_t id, bool onBackdrop) noexcept
        {
            if (m_pointerId != id) { return false; }
            Reset();
            return onBackdrop;
        }

        void Cancel(std::uint32_t id) noexcept
        {
            if (m_pointerId == id) { Reset(); }
        }

        void Reset() noexcept { m_pointerId.reset(); }

    private:
        std::optional<std::uint32_t> m_pointerId;
    };
}
