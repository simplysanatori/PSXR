// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrGameList.h"

#include "pcsx2/Host.h"

#include "common/Console.h"
#include "common/FileSystem.h"

#include "vr/shell/game_scan.h"

#include <chrono>
#include <mutex>

namespace
{
std::mutex s_mutex;
std::vector<PsxrGameList::Game> s_games; // s_mutex
} // namespace

namespace PsxrGameList
{
	void Rescan()
	{
		namespace Games = PSXR::VR::Games;
		using FrameXr::Menu::GameSystem;
		const auto start = std::chrono::steady_clock::now();
		const std::vector<std::string> folders = Host::GetBaseStringListSetting("GameList", "Paths");
		const std::vector<std::string> recursive = Host::GetBaseStringListSetting("GameList", "RecursivePaths");
		std::vector<Game> games;
		for (const FrameXr::Menu::GameEntry& g : Games::ScanFolders(folders, recursive))
		{
			if (g.system != GameSystem::PS1 && g.system != GameSystem::PSP)
				continue; // PCSX2's own scan has the PS2 games
			Game game;
			game.system = g.system == GameSystem::PS1 ? System::PS1 : System::PSP;
			GameList::Entry& e = game.entry;
			e.type = GameList::EntryType::PS1Disc; // a disc of the list's own kinds: Properties, covers
			e.path = g.path;
			e.serial = g.game_id;
			e.title = g.title;
			e.region = GameList::Region::Other;
			FILESYSTEM_STAT_DATA sd;
			if (FileSystem::StatFile(g.path.c_str(), &sd))
			{
				e.total_size = static_cast<u64>(sd.Size);
				e.last_modified_time = sd.ModificationTime;
			}
			games.push_back(std::move(game));
		}
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		Console.WriteLn("PSXR: %zu PS1 and PSP games in %zu folders (%.0f ms)", games.size(), folders.size() + recursive.size(), ms);
		std::scoped_lock lock{s_mutex};
		s_games = std::move(games);
	}

	std::vector<Game> Games()
	{
		std::scoped_lock lock{s_mutex};
		return s_games;
	}

	std::string ConsoleOf(const std::string& path)
	{
		const std::string normal = PSXR::VR::Games::NormalPath(path);
		std::scoped_lock lock{s_mutex};
		for (const Game& g : s_games)
		{
			if (g.entry.path == normal || g.entry.path == path)
				return SystemName(g.system);
		}
		return {};
	}

	const char* SystemName(System system)
	{
		switch (system)
		{
			case System::PS1: return "PS1";
			case System::PS2: return "PS2";
			case System::PSP: return "PSP";
		}
		return "";
	}
} // namespace PsxrGameList
