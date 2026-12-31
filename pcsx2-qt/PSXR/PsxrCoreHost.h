// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR qt-cores: pcsx2-qt's second core slot, as Azahar VR's alt_core_host is beside the 3DS: a PS1
// or PSP game from the list runs its libretro core (vr/libretro LibretroCore, psxr-vrhost's wiring
// vr/host/core_game.h) in this process while PCSX2's VM does not run, on the same settings store.
// VR: the headset's device and screen (PsxrVrHost's runtime and shell), as psxr-vrhost shows it.
// Flat: a Vulkan device of its own and the picture in pcsx2-qt's display window
// (vr/flat/flat_presenter.h), Flat 3D from the core's two views. VR and Flat switch live: the
// game's state goes over to a new core on the other device. The pad: PCSX2's controller 1 (its
// bindings) and, in VR, the headset's controllers. No Qt keywords and no PSXR headers here.

#pragma once

#include <functional>
#include <string>

class DisplaySurface;

namespace PSXR::VR
{
	class StereoScreen;
}

namespace PsxrCoreHost
{
	/// What pcsx2-qt's main window does for a game of this slot (the Qt thread).
	struct WindowHooks
	{
		/// The display window for Flat, made as for a PS2 game (null: none could be made).
		std::function<DisplaySurface*(bool fullscreen)> acquire;
		/// The display window goes, the list comes back.
		std::function<void()> release;
		/// A game started (`title`) or stopped (empty): the window's actions and title.
		std::function<void(bool running, const std::string& title)> state;
		/// A line for the player in the window (a game that could not start, and why).
		std::function<void(const std::string& text)> notice;
		/// A game that did not start in Flat, and why: a message box, as for a PS2 game.
		std::function<void(const std::string& text)> failed;
		/// Play on the VR menu's Games tab: any console's game, as from the list.
		std::function<void(const std::string& path, const std::string& console)> play;
	};
	void SetWindowHooks(WindowHooks hooks);

	/// Starts `path`, a game of `console` ("PS1", "PSP"), VR or Flat as the store says now; a
	/// game of this slot already running stops first. False: no core for it, or it would not load
	/// (an OSD message says which).
	bool Start(const std::string& path, const std::string& console, const std::string& state = {});
	/// Stops the game and waits for its core (the Qt thread).
	void Stop();
	/// A game of this slot runs (or is starting, or switching between VR and Flat).
	bool Running();
	/// A PS1 game drew on the headset's device in this run of the app, on NVIDIA (the Qt thread).
	/// From then on the driver spins 34 s or more in vkDestroySwapchainKHR for a window of PCSX2's
	/// own device (seen with 620.85.02 on X11; DuckStation's hardware renderer only, the reason is
	/// in the driver). PSXR's presenter isn't held, so PS2's Flat goes through it.
	bool WindowHolds();
	bool Paused();
	void SetPaused(bool paused);
	void Reset();
	/// Paused, then exactly one frame of the game (PCSX2's Frame Advance hotkey).
	void FrameAdvance();
	/// The slot's game shows in the headset (the Qt thread).
	bool InVr();
	/// A line for the player: the headset's toast, or the window's status bar (the Qt thread).
	void ShowMessage(const std::string& text);
	/// Loads a save state of the running game (a file its core made).
	void LoadState(const std::string& path);

	// PCSX2's own actions for a game of this slot (the Qt thread). The states are the VR menu's:
	// <saves>/states/<game key>.slot<N>.state, slots 1 to 10.
	static constexpr int kSlots = 10;
	std::string SlotPath(int slot);
	void SaveSlot(int slot);
	void LoadSlot(int slot);
	/// Flat: the window as shown (Flat 3D's layout); VR: the core's picture. In PCSX2's
	/// Snapshots folder, <game key>-<date and time>.png.
	void Screenshot();
	bool Fullscreen();
	void SetFullscreen(bool fullscreen);
	void SetFastForward(bool on);
	bool FastForward();
	/// The game's discs as its core counts them (0: one disc, or the core doesn't say), the one in.
	unsigned DiscCount();
	unsigned DiscIndex();
	/// The disc's label as the core names it ("Disc 2" in an .m3u's "file|label"); empty: none.
	std::string DiscLabel(unsigned index);
	void ChangeDisc(unsigned index);
	/// The running game's key and its path (Properties).
	std::string GameKey();
	std::string GamePath();
	/// "PS1" or "PSP" while Running, else empty.
	std::string Console();
	/// The running game's 3D (null: none), for the Qt pages and the Immersive hotkey. The Qt thread.
	PSXR::VR::StereoScreen* Stereo();

	/// VR or Flat as PsxrDesktop::IsFlat says now (PsxrVrHost's Follow while a game of this slot
	/// runs): the game goes over to the other device.
	void FollowFlat();
	/// The test driver: the core's pad from PCSX2's controller 1 now (1 << RETRO_DEVICE_ID_JOYPAD_*).
	unsigned DesktopPadButtons();
	/// The VR menu's Play (the Qt thread): the window's start path for the game.
	void PlayFromMenu(const std::string& path, const std::string& console);
	/// Before pcsx2-qt goes: the game stops.
	void Shutdown();
} // namespace PsxrCoreHost
