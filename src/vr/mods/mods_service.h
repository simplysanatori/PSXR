// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR mods: the Mods tab's service, Azahar VR's Qt side for it (citra_qt/frame_mods.cpp,
// frame_cheats.cpp, frame_alt_mods.cpp and frame_alt_cheats.cpp at c00087c07) for the running PS1,
// PS2 or PSP game, on its own thread. It reads the ps-game-fixes catalogue (catalog/mods.json,
// catalog/textures.json, cheats/libretro-index.tsv), keeps each game's cheats, installed mods and
// switches in <data>/mods/games/<key>.json, publishes the tab's model on the bus (mods_bus.h) and
// answers what the menu sends.
//
// What reaches the game: the codes switched on (cheats and code mods) and the settings mods on,
// as Wanted, which the core's side takes on its own thread (LibretroSink for PS1 and PSP:
// retro_cheat_set and psxr_ps1_ini; the PS2 sink in pcsx2-qt/PSXR/PsxrModsSink.cpp: PCSX2's
// Patch system). A disc patch is written to the image between two runs of the game: the game
// starts again (Restart the Game to Apply), and SetGame applies it before the core opens the file.
//
// Downloads go through Http::Get (https only). For tests the catalogue and the cheat files can be
// read from folders instead (PSXR_MODS_CATALOG, PSXR_MODS_LIBRETRO_DB): the app's default is the
// catalogue on GitHub.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "vr/mods/catalog.h"

namespace PSXR::Libretro {
class LibretroCore;
}

namespace PSXR::VR::Mods {

/// The running game, as the host knows it.
struct Game {
    std::string console; ///< "PS1", "PS2", "PSP"; "" no game
    std::string key;     ///< the serial, else the file's name (ShellGame::key)
    std::string title;
    std::string path;    ///< the game's file
    std::string crc;     ///< PS2: the ELF's CRC, upper-case hex ("F4715852"); "" unknown
    bool operator==(const Game&) const = default;
};

struct Config {
    std::string data_dir; ///< <data>/mods: games/, cache/, patches/, restore/
    /// The emulators' texture folders (the game's folder in it is its serial): "" none.
    std::string textures_ps1, textures_ps2, textures_psp;
};

/// Once, before the first game (any thread). Starts the service's thread.
void Configure(const Config& config);
/// The game that runs now ({} none), any thread. A disc patch waiting for the game is written
/// here, before it returns (the core must not have the file open yet).
void SetGame(const Game& game);
/// The game SetGame last gave ({} none).
Game CurrentGame();
/// PSXR next-memory: Azahar's Turn Off Custom Textures (the memory watch's question): off for the
/// running game only (Wanted's custom_textures 0), not saved; back as they were with the next game,
/// or when the player sets Custom Textures. Any thread.
void TexturesOffForMemory();

/// The core of the running game failed: the stop that follows is not a clean run (crash_watch.h).
/// Any thread, before SetGame({}).
void GameFailed();
/// The running game drew a frame (the crash guard counts its running time). Any thread.
void GameFrame();
/// What the crash guard turned off for the game running now, once it has run for 2 s, on the
/// service's thread (Azahar's sentence naming it). Without a hook the VR menu opens on it (Bus::AskOpenMenu); the
/// desktop's shows a message box in Flat. Answered with Command::TurnBackOn.
void SetTurnedOffHook(std::function<void(const std::string& text)> hook);

/// A code switched on, in the console's format: PS1 GameShark lines ("800618EC 6300"), PSP
/// CWCheat lines ("_L 0x... 0x..."), PS2 pnach lines ("patch=1,EE,...").
struct Code {
    std::string name;
    std::string text; ///< one line a pair, '\n' between
    bool operator==(const Code&) const = default;
};

/// What the running game gets now.
struct Wanted {
    uint64_t generation = 0;
    std::string console;
    std::string key;
    std::vector<Code> codes;
    std::vector<Catalog::Setting> settings; ///< of the game's emulator
    int custom_textures = -1; ///< -1 leave it; 0 off, 1 on (the emulator's texture replacement)
    uint64_t packs = 0;       ///< raised when a pack is switched or deleted: read the folder again
    /// PSXR next-files: Azahar's Preload. -1 leave it (also while no pack is in use); 0 off; 1 on
    /// (on and the pack fits now: preload_budget.h ShouldPreload)
    int preload = -1;
    /// PSXR next-memory: custom_textures is 0 for TexturesOffForMemory, not the player's choice (a
    /// sink that wrote it somewhere puts back what was there once this goes false again)
    bool textures_off_for_memory = false;
};
Wanted GetWanted();
uint64_t WantedGeneration();

/// PS2 (pcsx2-qt's own core): called on the service's thread whenever Wanted changes.
void SetPs2Sink(std::function<void(const Wanted&)> sink);

/// PS1 and PSP on a libretro core: the core's thread, before each frame (CoreGame). Applies a new
/// Wanted (retro_cheat_reset/set, psxr_ps1_ini, the texture option) and the test peeks. PSXR
/// achievements: with `no_codes` (Hardcore Mode) the core gets no cheats while it lasts.
void LibretroBeforeFrame(Libretro::LibretroCore& core, bool no_codes = false);

/// Tests (PSXR_MODS_PEEK="addr[:bytes],..."): RAM read back. The sinks call it with a reader of
/// the console's memory every 60 frames; it logs "mods: peek <addr> = <value>" on a change.
void PeekLog(const std::function<bool(uint32_t addr, int bytes, uint32_t* value)>& read);

} // namespace PSXR::VR::Mods
