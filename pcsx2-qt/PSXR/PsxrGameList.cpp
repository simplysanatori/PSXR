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
	GameList::Region RegionOf(const std::string& serial, const std::string& name_region)
	{
		using R = GameList::Region;
		// The serial's prefix (PS1 and PSP), as Redump and the PSP's own discs write them.
		struct Prefix
		{
			const char* prefix;
			R region;
		};
		static constexpr Prefix kPrefixes[] = {
			// PS1
			{"SLUS", R::NTSC_U}, {"SCUS", R::NTSC_U}, {"LSP", R::NTSC_U}, {"PAPX", R::NTSC_J},
			{"SLES", R::PAL_E}, {"SCES", R::PAL_E}, {"SCED", R::PAL_E}, {"SLED", R::PAL_E},
			{"SLPS", R::NTSC_J}, {"SLPM", R::NTSC_J}, {"SCPS", R::NTSC_J}, {"SCPM", R::NTSC_J}, {"SIPS", R::NTSC_J},
			{"SLKA", R::NTSC_K}, {"SCKA", R::NTSC_K},
			// PSP (UMD and PSN)
			{"ULUS", R::NTSC_U}, {"UCUS", R::NTSC_U}, {"NPUH", R::NTSC_U}, {"NPUG", R::NTSC_U}, {"NPUZ", R::NTSC_U},
			{"NPUF", R::NTSC_U}, {"NPUX", R::NTSC_U},
			{"ULES", R::PAL_E}, {"UCES", R::PAL_E}, {"NPEH", R::PAL_E}, {"NPEG", R::PAL_E}, {"NPEZ", R::PAL_E},
			{"NPEF", R::PAL_E}, {"NPEX", R::PAL_E},
			{"ULJS", R::NTSC_J}, {"ULJM", R::NTSC_J}, {"UCJS", R::NTSC_J}, {"UCJM", R::NTSC_J}, {"UCJB", R::NTSC_J},
			{"NPJH", R::NTSC_J}, {"NPJG", R::NTSC_J}, {"NPJJ", R::NTSC_J}, {"NPJF", R::NTSC_J},
			{"ULKS", R::NTSC_K}, {"UCKS", R::NTSC_K}, {"NPHH", R::NTSC_HK}, {"NPHG", R::NTSC_HK}, {"ULAS", R::NTSC_HK},
			{"UCAS", R::NTSC_HK},
		};
		for (const Prefix& p : kPrefixes)
		{
			if (serial.rfind(p.prefix, 0) == 0)
				return p.region;
		}
		// No serial (a .chd's sectors are compressed): the file name's region, "Title (USA)".
		static constexpr std::pair<const char*, R> kNames[] = {{"USA", R::NTSC_U}, {"Canada", R::NTSC_U},
			{"Japan", R::NTSC_J}, {"Europe", R::PAL_E}, {"UK", R::PAL_UK}, {"Germany", R::PAL_G}, {"France", R::PAL_F},
			{"Spain", R::PAL_S}, {"Italy", R::PAL_I}, {"Australia", R::PAL_AU}, {"Korea", R::NTSC_K}, {"Asia", R::NTSC_HK}};
		for (const auto& [name, region] : kNames)
		{
			if (name_region.rfind(name, 0) == 0)
				return region;
		}
		return R::Other;
	}

	void Rescan()
	{
		namespace Games = PSXR::VR::Games;
		using Common::GameSystem;
		const auto start = std::chrono::steady_clock::now();
		const std::vector<std::string> folders = Host::GetBaseStringListSetting("GameList", "Paths");
		const std::vector<std::string> recursive = Host::GetBaseStringListSetting("GameList", "RecursivePaths");
		std::vector<Game> games;
		for (const Games::Found& g : Games::ScanFolders(folders, recursive))
		{
			if (g.system != GameSystem::PS1 && g.system != GameSystem::PSP)
				continue; // PCSX2's own scan has the PS2 games
			Game game;
			game.system = g.system == GameSystem::PS1 ? System::PS1 : System::PSP;
			GameList::Entry& e = game.entry;
			e.type = GameList::EntryType::PS1Disc; // a disc of the list's own kinds: Properties, covers
			e.path = g.path;
			// The game's key as the VR shell makes it (GameFor): its serial, else its file's name. Its
			// Properties and per-game VR values go by it.
			e.serial = g.game_id.empty() ? g.file_name : g.game_id;
			e.title = g.title;
			e.region = RegionOf(g.game_id, g.region);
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

	std::string DetectConsole(const std::string& path)
	{
		using Common::GameSystem;
		switch (PSXR::VR::Games::SystemOf(path, PSXR::VR::Games::ReadDiscId(path)).value_or(GameSystem::N3DS))
		{
			case GameSystem::PS1: return "PS1";
			case GameSystem::PS2: return "PS2";
			case GameSystem::PSP: return "PSP";
			default: return {};
		}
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
