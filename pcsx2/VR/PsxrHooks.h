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
} // namespace PsxrHooks
