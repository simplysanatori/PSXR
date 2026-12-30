// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR desktop: where pcsx2-qt's VR host (pcsx2-qt/PSXR) reaches into the core. Null everywhere
// else (the libretro core, the runners): the core then runs as it always did.

#pragma once

struct Pcsx2Config;

namespace PsxrHooks
{
	/// After the settings are read into the config (VMManager::LoadCoreSettings): PSXR's own 3D
	/// sets the GS's stereo rendering for the headset or Flat 3D, whatever PCSX2's own page says.
	extern void (*AdjustConfig)(Pcsx2Config& config);
	/// Each vsync, on the CPU thread: the headset's controllers into the game's pad.
	extern void (*VSync)();
	/// A save state was loaded (VMManager::DoLoadState, the CPU thread): Immersive repairs and
	/// re-arms a hooked game camera, as the libretro core does after retro_unserialize.
	extern void (*StateLoaded)();
	/// PSXR qt-cores: a hotkey (its name, as Hotkeys.cpp lists it) while no VM runs: pcsx2-qt's
	/// PS1/PSP slot takes it when a game of its own plays. True: taken, PCSX2's handler not run.
	extern bool (*Hotkey)(const char* name, int pressed);
	/// PSXR's own menu in place of PCSX2's Big Picture: the hotkeys that open its pause menu, achievements
	/// and leaderboards call this, any thread (the VR menu in VR; Flat leaves full screen). While it is set,
	/// FullscreenUI shows its messages and progress but never a window of its own.
	extern void (*OpenMenu)();
} // namespace PsxrHooks
