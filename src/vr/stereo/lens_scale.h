// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// The size of Immersive's picture where the core draws a window of its own (the PS2: the game's own
// field of view), as Azahar VR's Full modes size their screen: Screen Size (a grip and its stick
// sideways) times Horizontal and Vertical Scale (both grips and the D-pad). The game draws that much
// more of its world (Azahar's Scale Mode: Field of View), so nothing is stretched. PS1 and PSP games
// are drawn for the headset's whole view and have no window to size.

#pragma once

#include <cstdint>
#include <string>

#include "vr/settings_store.h"

namespace PSXR::VR::LensScale {

struct Size {
    float size = 1.0f; ///< Layout::kMinSize..kMaxSize
    int across = 0;    ///< Horizontal Scale, percent (Layout::ScalePercent)
    int up = 0;        ///< Vertical Scale
};

/// The game's own values, else the global ones, on their grids.
Size Setting(const SettingsStore& settings, const std::string& game);

/// The XR thread, once a frame: eases towards `target` and publishes it. The first after Reset is
/// taken at once.
void Ease(const Size& target, int64_t now_ns);
void Reset();
/// Any thread: how much wider and taller than the game's own lens (tangents). False: no frame eased one.
bool Now(float out[2]);

} // namespace PSXR::VR::LensScale
