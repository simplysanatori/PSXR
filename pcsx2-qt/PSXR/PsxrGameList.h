// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR qt-cores: the PS1 and PSP games in pcsx2-qt's game list. PCSX2's own scan lists PS2 games
// (and PS1 discs it can't play); these come from the VR shell's scan of the same folders
// (vr/shell/game_scan.h: .m3u, .cue, .chd, .iso, .cso, .pbp; the serial from SYSTEM.CNF or
// PARAM.SFO), as the headset's Games tab has them. Starting one runs its libretro core
// (PsxrCoreHost). No Qt keywords and no PSXR headers here (pcsx2-qt's own files include it).

#pragma once

#include "pcsx2/GameList.h"

#include <optional>
#include <string>
#include <vector>

namespace PsxrGameList
{
	/// The systems of the list (vr/menu/games_snapshot.h GameSystem's numbers): what the System
	/// column and the chips show.
	enum class System : int
	{
		PS1 = 0,
		PS2 = 1,
		PSP = 2,
	};

	struct Game
	{
		GameList::Entry entry; ///< path, serial, title, region as the list shows them
		System system = System::PS1;
	};

	/// Scans PCSX2's game folders (GameList Paths and RecursivePaths) for PS1 and PSP games: the
	/// game list's refresh thread, after PCSX2's own scan.
	void Rescan();
	/// The games of the last scan.
	std::vector<Game> Games();
	/// "PS1" or "PSP" for a game of the last scan's path; empty for any other file.
	std::string ConsoleOf(const std::string& path);
	/// "PS1", "PS2" or "PSP" for any file, as the Games tab's scan tells them (its disc, else its
	/// folders' names, else its type: vr/shell/game_scan.h); empty for none of them.
	std::string DetectConsole(const std::string& path);
	/// A PS1 or PSP game's region from its serial's prefix (SLUS NTSC-U, SLES PAL, SLPS NTSC-J,
	/// ULUS, ULES, ULJM...), else from its file name's region ("USA", "Europe", "Japan").
	GameList::Region RegionOf(const std::string& serial, const std::string& name_region);
	/// "PS1", "PS2", "PSP".
	const char* SystemName(System system);
} // namespace PsxrGameList
