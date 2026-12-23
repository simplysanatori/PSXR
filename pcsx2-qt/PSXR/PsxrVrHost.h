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

namespace PSXR::VR
{
	class Runtime;
	class VrShell;
}
namespace PSXR::Libretro
{
	struct FrontendOptions;
}

namespace PsxrVrHost
{
	void Initialize(PSXR::VR::SettingsStore& store);
	void Shutdown();
	/// An OpenXR runtime with a headset was found the last time VR was asked for (true before).
	bool Available();
	/// VR is on now (the GS draws for the headset, or will when a game starts).
	bool Active();
	/// PSXR display: a game the VR shell works for runs (a PS2 game with its serial, or the PS1/PSP
	/// slot's): PSXR's window is not shown in the headset then (the Qt thread).
	bool GameRunning();
	/// The Qt pages' context: the running game's console and 3D, the controllers.
	PSXR::VR::UI::SettingState MenuContext();
	void ToggleImmersiveMode();
	/// PSXR online: the Games tab's folders read again (the Qt thread).
	void RescanGames();
	/// VR or Flat as PsxrDesktop::IsFlat says now (posted to the Qt thread).
	void FollowFlat();
	/// The GS is between two shared devices and gets no window (the GS thread asks).
	bool NoWindow();
	/// The GS is going between VR and Flat (any thread).
	bool Switching();
	void GameChanged(const std::string& serial);
	/// The test driver: a DualShock button pressed for a few frames ("cross", "start", "up"...).
	bool TestPress(const std::string& button);

	// PSXR qt-cores: the PS1/PSP slot (PsxrCoreHost) on the same runtime, shell and frontend.
	/// The frontend's options for either device (the headset's, or the slot's Flat one): the same
	/// folders, validation and Vulkan version.
	void FillFrontendOptions(PSXR::Libretro::FrontendOptions* options);
	/// The headset's session and device, made if there is none (the Qt thread). False: no runtime
	/// or headset.
	bool StartXrForCore();
	/// The headset's session and device go (the slot's Flat device takes the frontend; no PS2
	/// game runs).
	void StopXrForCore();
	PSXR::VR::Runtime* Xr();
	PSXR::VR::VrShell* Shell();
	/// The slot's game shows in the headset (true) or the window: toasts and the menu follow.
	void SetCoreMode(bool vr);
	/// The slot's game stopped: the shell and the 3D are PS2's again.
	void CoreEnded();
} // namespace PsxrVrHost
