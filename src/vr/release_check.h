// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// PSXR's own releases (Boto VR's SelfUpdate/Release.h, the part a notice needs): is a release's tag newer than
// this build, and is a link PSXR's own release page. Only x.y.z versions, with or without a leading v: the
// workflows make no others, and a tag of any other shape is never offered.

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace VR::ReleaseCheck {

inline constexpr const char* kLatestUrl = "https://api.github.com/repos/simplysanatori/PSXR/releases/latest";
inline constexpr std::string_view kReleasePage = "https://github.com/simplysanatori/PSXR/releases/tag/";
inline constexpr std::int64_t kCheckEverySeconds = 24 * 60 * 60;

using Version = std::array<std::uint32_t, 3>;

inline std::optional<Version> Parse(std::string_view s) {
    if (!s.empty() && s.front() == 'v')
        s.remove_prefix(1);
    Version v{};
    for (std::size_t part = 0; part < v.size(); ++part) {
        if (part > 0) {
            if (s.empty() || s.front() != '.')
                return std::nullopt;
            s.remove_prefix(1);
        }
        std::size_t n = 0;
        while (n < s.size() && s[n] >= '0' && s[n] <= '9')
            v[part] = v[part] * 10 + static_cast<std::uint32_t>(s[n++] - '0');
        if (n == 0 || n > 6 || (n > 1 && s.front() == '0'))
            return std::nullopt;
        s.remove_prefix(n);
    }
    return s.empty() ? std::optional(v) : std::nullopt;
}

inline bool IsNewer(std::string_view tag, std::string_view current) {
    const auto a = Parse(tag), b = Parse(current);
    return a && b && *a > *b;
}

/// The page to open for a tag GitHub answered with; empty for a tag that is not a version.
inline std::string_view Bare(std::string_view tag) {
    if (!Parse(tag))
        return {};
    return tag.front() == 'v' ? tag.substr(1) : tag;
}

/// True when a day has passed since the last check, or the clock went back.
inline bool Due(std::int64_t now, std::int64_t last) {
    return last <= 0 || now < last || now - last >= kCheckEverySeconds;
}

} // namespace VR::ReleaseCheck
