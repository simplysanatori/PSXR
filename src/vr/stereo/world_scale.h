// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-scale: Azahar VR's World Scale as the cores use it. Azahar eases the screen's distance
// (immersive.cpp full_distance: Layout::RatioRamp at ln 4 a second, kTauS), and the distance goes
// with the percent, so the percent is eased here the same way: the XR thread once a frame (Ease),
// towards the game's setting or the grip's value while it holds; the cores read it each frame
// (RETRO_ENVIRONMENT_PSXR_GET_WORLD_SCALE, vr/libretro/vr_calls.cpp), so a change shows at once
// and never as a jump. A core whose frontend doesn't answer reads <prefix>_world_scale instead
// (vr/stereo/stereo_screen.h). 100 is the game's own scale; more makes the world feel bigger:
// a core's game units a metre are its own times 100 / percent.

#pragma once

#include <cstdint>
#include <string>

#include "vr/settings_store.h"

namespace PSXR::VR::WorldScale {

/// The game's World Scale (its own value, else the global one), clamped to 10..400.
float Setting(const SettingsStore& settings, const std::string& game);

/// The XR thread, once a frame: eases towards `target` percent and publishes the value. The first
/// value after Reset is taken at once.
float Ease(float target, int64_t now_ns);
/// No game (or a new one): nothing published until the next Ease, which takes its value at once.
void Reset();
/// Any thread: the eased percent now, or 0 before a frame eased one.
float Now();
/// Any thread: what the last Ease eased towards (clamped), or 0.
float Target();

} // namespace PSXR::VR::WorldScale
