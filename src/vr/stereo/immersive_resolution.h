// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Immersive's Internal Resolution, ported from Azahar VR (src/video_core/vr_immersive.h
// AdjustResolution, steam-frame 5b2071420): while Immersive runs the game is drawn two resolution
// steps higher, as its picture covers much more of the view (CitraVR's rule). Capped at 8x
// (SteamVR on the Frame scales down layers wider than 3458 px), never under the setting. Azahar's
// Quest build takes no steps (Quest 2 / XR Elite GPU budget); PSXR does the same on every
// standalone headset, the Frame too: there Dragon Quest VIII at 4x (the 2x setting and two steps)
// took 34 ms a picture, at 3x 18 to 23 (2026-12-22). Dynamic Resolution goes under it to 1x.

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <utility>

#include "vr/platform.h"
#include "vr/settings_keys.h"

namespace PSXR::VR {

/// The Internal Resolution a game is drawn at: `base` (the setting) or, in Immersive, Azahar's
/// two steps more.
inline int ImmersiveResolution(int base, bool immersive, bool standalone = Platform::Standalone()) {
    const int steps = standalone ? 0 : 2;
    constexpr int kMaxScale = 8;
    if (!immersive) {
        return base;
    }
    return std::min(base + steps, std::max(base, kMaxScale));
}

/// PSXR next-rows: the Internal Resolution the core was last told (the Stats tab's Resolution,
/// Azahar's DynamicResolution::g_drawn); 0 before a game.
inline std::atomic<uint32_t> g_drawn_scale{0};

/// A console's Internal Resolution key, default and largest value.
struct InternalResolutionKey {
    const char* key;
    int fallback;
    int max;
};

inline InternalResolutionKey InternalResolutionFor(const std::string& console) {
    if (console == "PS1") {
        return {Keys::kInternalResolutionPs1, Keys::kInternalResolutionPs1Default,
                Keys::kInternalResolutionPs1Max};
    }
    if (console == "PSP") {
        return {Keys::kInternalResolutionPsp, Keys::kInternalResolutionPspDefault,
                Keys::kInternalResolutionPspMax};
    }
    return {Keys::kInternalResolutionPs2, Keys::kInternalResolutionPs2Default,
            Keys::kInternalResolutionPs2Max};
}

/// The core option and its value for a multiplier (PS1 "4", PSP "1440x816", PS2 "3x").
inline std::pair<std::string, std::string> InternalResolutionOption(const std::string& console,
                                                                    int scale) {
    if (console == "PS1") {
        return {"psxr_ps1_resolution_scale", std::to_string(scale)};
    }
    if (console == "PSP") {
        return {"ppsspp_internal_resolution",
                std::to_string(480 * scale) + "x" + std::to_string(272 * scale)};
    }
    return {"armsx2_upscale", std::to_string(scale) + "x"};
}

} // namespace PSXR::VR
