// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR Immersive for PS2 (ps2-immersive lane): the headset pose moves the game's own camera, per game, through
// the VR camera profiles ported from PenguinScreen2 (pcsx2/VR/CameraDriver.*, VRProfileDB.*). This file is the
// libretro side: core options armsx2_immersive / armsx2_immersive_ok, the pose from the frontend
// (GET_VR_FRAME_STATE), and whether the frame just drawn followed the head (RETRO_VIDEO_VIEWS_FLAG_TRACKED).

#pragma once

#include "libretro.h"

namespace PSXRImmersive
{
	/// Reads armsx2_immersive (startup and every option update).
	void ApplyOptions(retro_environment_t env);

	/// Start of retro_run: the head pose for the EE's next vsync.
	void BeforeFrame(retro_environment_t env);

	/// The camera driver wrote the head into the game's camera at the last vsync: the frame is tracked.
	bool Tracked();

	/// A tracked frame is about to be presented: the eyes and lens it was drawn with
	/// (RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES). `take`: VKLibretro::Frame::take.
	/// `stereo`: the frame holds a picture for each eye.
	void ShownFrame(retro_environment_t env, unsigned take, bool stereo);

	/// End of retro_run: the armsx2_immersive_ok read-back (RETRO_ENVIRONMENT_SET_VARIABLE) when it changes.
	void AfterFrame(retro_environment_t env);

	/// A save state was loaded.
	void OnStateLoaded();

	/// Game unloaded: off, nothing reported.
	void Reset();
}
