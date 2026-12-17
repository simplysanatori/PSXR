// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Texture Filter (Azahar VR's row, Settings, Graphics), each console with its own core's
// filters. Left out: PS1's filters that blend their edges (they need dual-source blending), PS2's
// Bilinear (Forced) (it breaks 2D drawing in some games), and the PSP's and PS2's texture
// upscalers (CPU work, no filter).

#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include "vr/settings_keys.h"

namespace PSXR::VR {

inline const char* TextureFilterKey(const std::string& console) {
    return console == "PS1"   ? Keys::kTextureFilterPs1
           : console == "PSP" ? Keys::kTextureFilterPsp
                              : Keys::kTextureFilterPs2;
}

/// The core options a choice sets (the row's index: menu_settings.cpp's order).
inline std::vector<std::pair<std::string, std::string>> TextureFilterCoreOptions(
    const std::string& console, int choice) {
    const auto at = static_cast<std::size_t>(std::clamp(choice, 0, 3));
    if (console == "PS1") {
        constexpr std::array<const char*, 4> kPs1{"Nearest", "BilinearBinAlpha", "JINC2BinAlpha",
                                                  "xBRBinAlpha"};
        return {{"psxr_ps1_texture_filter", kPs1[at]}};
    }
    if (console == "PSP") {
        constexpr std::array<const char*, 4> kPsp{"Auto", "Nearest", "Linear", "Auto max quality"};
        return {{"ppsspp_texture_filtering", kPsp[at]}};
    }
    constexpr std::array<const char*, 4> kPs2{"Bilinear (PS2)", "Nearest",
                                              "Bilinear (Forced excluding sprites)",
                                              "Bilinear (PS2)"};
    return {{"armsx2_texture_filtering", kPs2[at]},
            {"armsx2_anisotropic_filtering", at == 3 ? "8" : "0"}};
}

} // namespace PSXR::VR
