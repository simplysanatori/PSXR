// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR desktop: the VR host inside pcsx2-qt (PLAN.md: one process, one XR-owned Vulkan device;
// PCSX2 runs native). VR: the OpenXR runtime makes the Vulkan device (vr/libretro's StartVulkan),
// the GS adopts it through ARMSX2's VKLibretro seam and hands each frame to the VR screen
// (vr/session.h Runtime) with no swapchain of its own; the VR menu (vr/shell VrShell) works PCSX2
// through CoreControl and the controllers reach the game's pad at each vsync. Flat: the GS has its
// own device and the window again. The switch is live: a new GS device for the running game, its
// state kept (GSSwitchDevice). PSXR's own 3D (vr/stereo StereoScreen) sets the GS's stereo
// rendering for both: the headset's eyes, and Flat 3D's side-by-side picture in the window.
// Internal to pcsx2-qt/PSXR (PsxrDesktop.h is what pcsx2-qt calls).

#pragma once

#include <string>

#include "vr/menu/menu_settings.h"
#include "vr/settings_store.h"

namespace PsxrVrHost
{
	void Initialize(PSXR::VR::SettingsStore& store);
	void Shutdown();
	/// An OpenXR runtime with a headset was found the last time VR was asked for (true before).
	bool Available();
	/// VR is on now (the GS draws for the headset, or will when a game starts).
	bool Active();
	/// The Qt pages' context: the running game's console and 3D, the controllers.
	PSXR::VR::UI::SettingState MenuContext();
	void ToggleImmersiveMode();
	/// VR or Flat as PsxrDesktop::IsFlat says now (posted to the Qt thread).
	void FollowFlat();
	void GameChanged(const std::string& serial);
	/// The test driver: a DualShock button pressed for a few frames ("cross", "start", "up"...).
	bool TestPress(const std::string& button);
} // namespace PsxrVrHost
