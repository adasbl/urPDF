#pragma once

#include <array>
#include <optional>
#include <string_view>

namespace urpdf
{
    using ReleaseVersion = std::array<unsigned, 3>;

    // The release workflow publishes vX.Y.Z and marks 0.x releases as prereleases.
    constexpr std::optional<ReleaseVersion> ParseVersion(std::wstring_view text)
    {
        if (text.starts_with(L'v')) { text.remove_prefix(1); }
        ReleaseVersion version{};
        for (auto& part : version)
        {
            if (&part != &version.front())
            {
                if (!text.starts_with(L'.')) { return {}; }
                text.remove_prefix(1);
            }
            auto digits = text.find_first_not_of(L"0123456789");
            if (digits == text.npos) { digits = text.size(); }
            if (!digits || digits > 5 || (digits > 1 && text.front() == L'0')) { return {}; }
            for (auto c : text.substr(0, digits)) { part = part * 10 + (c - L'0'); }
            if (part > 65535) { return {}; }
            text.remove_prefix(digits);
        }
        if (!text.empty()) { return {}; }
        return version;
    }

    struct ReleaseSelection
    {
        ReleaseVersion installed;
        std::optional<ReleaseVersion> latest;

        bool IncludeBeta() const { return installed.front() == 0; }

        bool Consider(std::wstring_view tag, bool draft, bool prerelease)
        {
            if (draft || (prerelease && !IncludeBeta())) { return false; }
            auto version = ParseVersion(tag);
            if (!version || version <= latest) { return false; }
            latest = version;
            return true;
        }
    };
}
