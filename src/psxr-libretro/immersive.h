// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR Immersive for PS1 (ps1-immersive lane): the headset pose moves the game's camera.
// The GTE side is GTE::ImmersiveView (src/core/gte.h); this file turns libretro's VR frame state and the core
// options into it, and reports the frame as tracked.

#pragma once

#include "libretro.h"

#include <vector>

namespace PSXRImmersive {

/// The core options this feature adds (appended to the core's own list).
void AppendVariables(std::vector<retro_variable>& vars);

/// Reads the options (load and every option update).
void ApplyOptions(retro_environment_t env);

/// Before System::ExecuteFrame: the pose for this frame, handed to the GTE at the game's next buffer swap.
void BeforeFrame(retro_environment_t env);

/// After the frame is presented: views (tracked), the psxr_ps1_immersive_ok read-back.
void AfterFrame(retro_environment_t env, unsigned width, unsigned height);

/// A state was loaded: the boot grace (BIOS logo) is over.
void OnStateLoaded();

/// Game loaded, unloaded or reset: back to no Immersive, nothing learnt, the boot grace again (BIOS logo).
void Reset(retro_environment_t env);

} // namespace PSXRImmersive
