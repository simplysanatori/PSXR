// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR achievements: RetroAchievements for PS1, PS2 and PSP games, one rcheevos rc_client for all
// three over the running game's memory. One sign-in, one set of settings (PCSX2's own keys) and one
// place that says things, for the VR menu and the Qt page. PCSX2's own client is never made:
// pcsx2/Achievements.cpp asks this one (pcsx2-qt/PSXR/PsxrAchievements.cpp).
//
// Threads: two of its own do the network's and the disc's work. The game's thread calls the
// functions under "The game"; everything else returns at once, from any thread. With no login, or
// with Achievements off, nothing goes out.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "frame_xr/menu/games_snapshot.h"
#include "vr/achievements/game_hash.h"

namespace PSXR::VR {
class SettingsStore;
}

namespace PSXR::VR::Achievements {

struct Host {
    std::string version;               ///< PSXR's, for "PSXR/<version>"
    SettingsStore* settings = nullptr; ///< outlives the session
    std::string unlock_sound;          ///< a .wav ("" or not there: none)
    std::function<void(bool on)> hardcore_changed; ///< on the thread that changed it, not to wait there
};

/// Reads RetroAchievements.key (vr/online/key_files.h: SetDataDir first) and starts the threads.
void Init(Host host);
/// Waits for an unlock still on its way (a few seconds at most).
void Shutdown();
bool Running();
/// Signed in, and Achievements is on.
bool Active();
/// The settings it was given (null: not running).
SettingsStore* Settings();

// ---- The player ----

/// The password goes to the server and nowhere else; its token is kept in RetroAchievements.key.
void SignIn(const std::string& user, const std::string& password);
void SignOut();

struct Achievement {
    uint32_t id = 0;
    std::string title;
    std::string description;
    uint32_t points = 0;
    bool unlocked = false;
    bool unsupported = false; ///< reads memory this console's core doesn't show
    std::string progress;     ///< "3/10", or ""
    bool operator==(const Achievement&) const = default;
};

struct View {
    std::string user; ///< "": signed out
    bool signing_in = false;
    bool enabled = false;  ///< Achievements is on
    bool playing = false;  ///< a game runs
    bool loading = false;  ///< its set is on its way
    bool hardcore = false; ///< Hardcore Mode is on for this game now
    std::string game;      ///< its name at RetroAchievements; "": not known there
    std::string failure;   ///< why there is no set, for the page ("" none)
    int unlocked = 0, total = 0;
    int points_unlocked = 0, points = 0;
    std::vector<Achievement> list; ///< the locked ones, then the unlocked

    std::string message; ///< the last sign-in message, for a place without toasts
    uint32_t messages = 0;
    bool operator==(const View&) const = default;
};
/// Never null. The same pointer until something changes.
std::shared_ptr<const View> GetView();
bool HasUnlockSound();

/// What to show in the game: a badge, a line and a smaller one under it.
struct Notice {
    enum class Kind { Game, Unlocked, Progress, Leaderboard, Message };
    Kind kind = Kind::Message;
    std::string title;
    std::string detail; ///< "" none
    std::shared_ptr<const FrameXr::Menu::GameIcon> badge; ///< null: none
};
/// Who shows them; null: nobody. Called on any of the session's threads or the game's.
void SetNotice(std::function<void(const Notice&)> show);

// ---- The game ----

/// Up to `bytes` from the address in RetroAchievements' own map of the console; how many there were.
using ReadMemory = std::function<uint32_t(uint32_t address, uint8_t* out, uint32_t bytes)>;

struct Game {
    Console console = Console::PS2;
    std::string path; ///< hashed on the session's thread when there is no hash
    std::string hash;
    ReadMemory read;
    /// Hardcore Mode, when it is on, counts from here; false: only GameReset turns it on (PS2, whose
    /// games start other executables on the way, each its own game to PCSX2).
    bool from_start = true;
    /// The game that just stopped goes on in another core (VR <-> Flat): Hardcore Mode stays as it was.
    bool goes_on = false;
};
/// Another game: the one before ends.
void GameStarted(Game game);
void GameStopped();
/// After each frame. The first one says the memory is there: the set loads from then on.
void Frame();
/// The console was reset. True: Hardcore Mode went on or off with it.
bool GameReset(bool booting = false);

/// Loading states, cheats, frame advance and slow motion are off. Any thread, no lock.
bool HardcoreActive();
/// Hardcore Mode would be on for a game started now.
bool HardcoreWanted();
/// Off until the next reset.
void DisableHardcore();

/// The progress to keep with a save state (empty: none), and back. An empty one, from a state saved
/// without achievements, starts the progress again. While the set loads it waits for it.
std::vector<uint8_t> SaveProgress();
void LoadProgress(std::span<const uint8_t> progress);

/// A save state's file with the progress behind the core's own bytes, and the two apart again.
void AppendProgress(std::vector<uint8_t>* state);
/// The progress in `state` (empty: none), cut off it.
std::vector<uint8_t> TakeProgress(std::vector<uint8_t>* state);

/// "PSXR/<version> (Linux) rcheevos/<version>".
std::string UserAgent(const std::string& version);

} // namespace PSXR::VR::Achievements
