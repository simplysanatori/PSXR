// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR mods: pcsx2-qt's side of the mods service (src/vr/mods/mods_service.h): PCSX2's folders,
// the running PS2 game, and what reaches it (the codes through PCSX2's Patch system, Custom
// Textures as the game's LoadTextureReplacements). The PS1 and PSP cores get theirs through
// CoreGame (vr/host/core_game.cpp).

#pragma once

#include <functional>
#include <string>

#include "frame_xr/menu/games_snapshot.h"

namespace PSXR::VR
{
	class SettingsStore;
}

namespace PsxrMods
{
	/// Once (later calls do nothing): the service with PCSX2's folders, and the PS2 sink.
	void Init();
	/// The Qt thread: the PS2 game now (its serial; "" none).
	void GameChanged(const std::string& serial);
	/// The CPU thread, each vsync: the test peeks (PSXR_MODS_PEEK).
	void VSync();

	/// PSXR covers: the Games tab's list through the covers (vr/covers/cover_feed.h), in
	/// <data>/covers/vr/, on to `to_shell`. Stop it after the library and before the shell.
	std::function<void(FrameXr::Menu::GamesList)> Covers(PSXR::VR::SettingsStore& store,
		std::function<void(FrameXr::Menu::GamesList)> to_shell);
	void StopCovers();
} // namespace PsxrMods
