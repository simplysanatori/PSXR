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
		bool valid = false;
	};

	/// PSXR: what the driver knows about the running game, for the core's read-back and log.
	struct Status
	{
		std::string serial;
		bool has_profile = false; ///< a profile with a camera block matched the disc
		bool drivable = false;    ///< ... and this port can drive it (immersive_ok)
		bool armed = false;       ///< switched on, pose valid, guards pass: writing this vsync
		bool tracking = false;    ///< armed, and the game's camera took the head lately (PSXR: headBasis counter)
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

	/// A save state was loaded: everything the driver remembered about guest memory is stale.
	void OnStateLoaded();

	void HeadEulerYXZ(const float q[4], float out[3]);
}
