// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR shell: the Games tab's list from the game folders in the settings store (PCSX2's keys,
// GameList/Paths and GameList/RecursivePaths). Each file the cores take (.iso .bin .img .cue .chd
// .cso .zso .pbp .elf .m3u) becomes a GameEntry with its console. The console comes from the disc
// (SYSTEM.CNF, PARAM.SFO: disc_id.h), else from the folder's name (psx/ps1, ps2, psp), else from
// the file type (a CD is PS1, a DVD or an .elf PS2, .cso PSP). Hidden folders are skipped, and so
// are a .bin that a .cue in its folder names and a .bin, .img or .iso with no disc in it (BIOS
// files).

#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "vr/menu/games_snapshot.h"
#include "vr/settings_store.h"
#include "vr/shell/disc_id.h"

namespace PSXR::VR::Games {

/// The folders a setting names: one a line (a ';' between them also works).
std::vector<std::string> SplitFolders(const std::string& value);

/// The console of a file: from its disc, else its folders' names, else its type.
FrameXr::Menu::GameSystem SystemOf(const std::string& path, const DiscId& disc);

/// One file as a list row (title and region from the file's name: "Title (Region) (...)").
FrameXr::Menu::GameEntry EntryFor(const std::string& path, const DiscId& disc);

/// The games in `folders` (only their own files) and `recursive` (all below), each file once.
std::vector<FrameXr::Menu::GameEntry> ScanFolders(const std::vector<std::string>& folders,
                                                  const std::vector<std::string>& recursive);

/// A path as the list and the running game name it (lexically normal), so the two compare.
std::string NormalPath(const std::string& path);

/// Scans the folders off the caller's thread: once at Start and again when the folder settings
/// change, then hands the new list to `publish` (on its own thread).
class GameLibrary {
public:
    using Publish = std::function<void(FrameXr::Menu::GamesList)>;
    GameLibrary(SettingsStore& store, Publish publish);
    ~GameLibrary();
    GameLibrary(const GameLibrary&) = delete;
    GameLibrary& operator=(const GameLibrary&) = delete;

    void Start();
    void Rescan();
    /// Blocks until the scan asked for so far is published (tests).
    void WaitIdle();

private:
    void Worker();

    SettingsStore& store;
    Publish publish;
    int subscription[2] = {0, 0};
    std::mutex mutex;
    std::condition_variable cv;
    bool wanted = false, busy = false, quit = false;
    std::thread thread;
};

} // namespace PSXR::VR::Games
