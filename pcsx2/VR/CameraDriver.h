// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

// PSXR: ported from PenguinScreen2 (PenguinVRLab/PenguinScreen2, pcsx2/VR/CameraDriver.h): the per-vsync
// camera driver that writes the head pose into a game's EE memory from its profile. PSXR's interface: the
// libretro core sets the switch and the head pose (SetEnabled, SetHead) and asks what it found (Status);
// PenguinScreen2's padLook, directLook, world projection, display fit and split screen are not part of it.

#pragma once

#include "common/Pcsx2Types.h"

#include <string>

namespace VR::CameraDriver
{
	/// PSXR: the head, in the frontend's reference space (OpenXR: right-handed, +Y up, -Z forward; metres).
	struct HeadSnapshot
	{
		float orientation[4] = {0.0f, 0.0f, 0.0f, 1.0f}; ///< x, y, z, w
		float position[3] = {};
		/// PSXR: Camera Pullback, metres back along the game camera's own axis (World Scale already in it, as in
		/// `position`), for a profile whose headBasis has `pullback`.
		float pullback = 0.0f;
		/// PSXR: how much wider and taller than the game's own its picture is drawn and shown, for a profile whose
		/// camera.lens has `scaleAddress` (Azahar VR's Screen Size, Horizontal and Vertical Scale).
		float lens_scale[2] = {1.0f, 1.0f};
		bool valid = false;
		u32 serial = 0; ///< PSXR: the frontend's pose this came from (the core's own count; 0: none)
	};

	/// PSXR: a pose the game's camera took (its headBasis cave ran with it), and the lens it drew with.
	struct Take
	{
		u32 id = 0;           ///< counts takes, from 1
		u32 serial = 0;       ///< HeadSnapshot::serial of the head the camera took
		float fov_tan_v = 0;  ///< tan of half the vertical field of view (0: the profile has no lens)
		float fov_tan_h = 0;  ///< the same, horizontal
		float units_per_metre = 0; ///< the game's world scale (0: not measured)
	};

	/// PSXR: what the driver knows about the running game, for the core's read-back and log.
	struct Status
	{
		std::string serial;
		bool has_profile = false; ///< a profile with a camera block matched the disc
		bool drivable = false;    ///< ... and this port can drive it (immersive_ok)
		bool armed = false;       ///< switched on, pose valid, guards pass: writing this vsync
		bool tracking = false;    ///< armed, and the game's camera took the head lately (PSXR: headBasis counter)
		bool has_pullback = false; ///< the profile's caves can move the camera back (headBasis pullback, and a scale)
		bool has_scale = false;   ///< the profile has a lens and the world's scale: each eye its own picture
		bool has_window = false;  ///< the profile's caves can draw a wider and taller picture (camera.lens scaleAddress)
		unsigned writes = 0;      ///< camera ops written at the last armed vsync
	};

	/// Any thread. Off: every op the driver wrote is handed back to the game at the next vsync.
	void SetEnabled(bool on);
	/// Any thread: the head pose for the next vsync.
	void SetHead(const HeadSnapshot& head);
	/// Any thread.
	Status GetStatus();

	/// The EE thread, every vsync (VMManager::Internal::VSyncOnCPUThread).
	void Apply();

	/// PSXR, the EE thread at a vsync (after Apply, as the vsync goes to the GS): the latest take's id (0: none).
	u32 FrameTag();
	/// PSXR, any thread: the latest take. False: none yet.
	bool LatestTake(Take* out);
	/// PSXR, the GS thread: the tag of the vsync it is presenting (MTGS hands it over with the vsync).
	void SetGsTag(u32 tag);
	u32 GsTag();
	/// PSXR, any thread: the take `back` takes before the one tagged `tag`. False: not kept any more, or none.
	bool TakeBefore(u32 tag, u32 back, Take* out);

	/// A save state was loaded: everything the driver remembered about guest memory is stale.
	void OnStateLoaded();

	void HeadEulerYXZ(const float q[4], float out[3]);
}
