// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR display: the eye image size PSXR draws for, from the runtime's recommended one
// (XrViewConfigurationView: SteamVR's per-app Render Resolution on the Frame, resolutionOverride),
// kept inside what every GPU PSXR runs on can make: the Steam Frame's Adreno 750 (Turnip) takes no
// image side over 3456 pixels (frame-dev platform quirks). Images that hold both eyes side by side
// (the Diorama's projection swapchain) keep their whole width under it. No OpenXR calls.

#pragma once

#include <algorithm>
#include <cstdint>

namespace PSXR::VR {

/// The longest side of any image PSXR makes for the headset.
inline constexpr uint32_t kMaxImageSide = 3456;
/// Before the runtime says (and without a headset): Azahar VR's fallback eye.
inline constexpr uint32_t kFallbackEyeSide = 1440;

struct EyeSize {
    uint32_t width = 0, height = 0;
};

/// The eye to draw for: the recommended size (`max_*` the runtime's own limit, 0 none), at most
/// kMaxImageSide / `across` wide when `across` eyes sit side by side in one image, and its height
/// at most kMaxImageSide. A zero recommended size gives the fallback.
constexpr EyeSize EyeFor(uint32_t rec_w, uint32_t rec_h, uint32_t max_w, uint32_t max_h,
                         uint32_t across = 1) {
    EyeSize e{rec_w ? rec_w : kFallbackEyeSide, rec_h ? rec_h : kFallbackEyeSide};
    if (max_w) {
        e.width = std::min(e.width, max_w);
    }
    if (max_h) {
        e.height = std::min(e.height, max_h);
    }
    e.width = std::min(e.width, kMaxImageSide / std::max<uint32_t>(across, 1));
    e.height = std::min(e.height, kMaxImageSide);
    return e;
}

} // namespace PSXR::VR
