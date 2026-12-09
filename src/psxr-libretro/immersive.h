// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR Immersive for PS1 (ps1-immersive lane): the headset pose moves the game's camera.
// The GTE side is GTE::ImmersiveView (src/core/gte.h); this file turns libretro's VR frame state and the core
// options into it, and reports the frame as tracked.

#pragma once

#include "libretro.h"
#include "test_host/psxr_libretro_vr.h"

#include <vector>

namespace PSXRImmersive {

/// The core options this feature adds (appended to the core's own list).
void AppendVariables(std::vector<retro_variable>& vars);

/// Reads the options (load and every option update).
void ApplyOptions(retro_environment_t env);

/// Before System::ExecuteFrame: the pose for this frame, handed to the GTE at the game's next buffer swap.
void BeforeFrame(retro_environment_t env);

/// After the frame is presented: the psxr_ps1_immersive_ok read-back, the game's camera shape.
void AfterFrame(retro_environment_t env);

/// The presented picture was drawn by the head camera: true, with the poses and field of view it was drawn for
/// (frontend space, as GET_VR_FRAME_STATE gave them; both eyes at the head's centre when `stereo` is false, i.e.
/// one picture for both eyes). The views themselves are sent by libretro_core.cpp (one place for Geometry 3D and
/// Immersive).
bool ShownPoses(retro_vr_frame_state* out, bool stereo);

/// A state was loaded: the boot grace (BIOS logo) is over.
void OnStateLoaded();

/// Game loaded, unloaded or reset: back to no Immersive, nothing learnt, the boot grace again (BIOS logo).
void Reset(retro_environment_t env);

} // namespace PSXRImmersive
