// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online: the player's RomM server for the VR menu and the Qt page (Boto VR's
// UICommon/RomMSession, 9c1a1418ce): sign in with a code, browse, download a game into the games
// folder. One session for both, so either shows what the other did. Two threads of its own do all
// of the network's and the disk's work; every function here returns at once, from any thread.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace PSXR::VR::Online::RomM {

struct Game {
    enum class State {
        Ready,
        Present,    ///< in a games folder
        Unplayable, ///< an archive this build can't unpack, or a name no file can have
    };
    std::string name;
    uint64_t size = 0; ///< 0: not known
    State state = State::Ready;
    bool operator==(const Game&) const = default;
};

inline constexpr int kPerPage = 6; ///< Boto's

enum Console { PS1, PS2, PSP, ConsoleCount };
inline constexpr const char* kConsoleNames[ConsoleCount] = {"PS1", "PS2", "PSP"};

struct View {
    std::string server; ///< its host's name; empty: none
    bool signed_in = false;
    bool connecting = false;
    // Waits for the player to allow it on the server's page: the code, and where to type it.
    std::string code;
    std::string code_address;

    // The page of games.
    int console = PS1;
    std::string search;
    int page = 0;
    int total = 0;
    bool loading = false;
    std::string failure;
    std::vector<Game> games;

    int downloading = -1;        ///< in games, or -1
    bool is_downloading = false; ///< also a game of another page
    bool unpacking = false;      ///< of the download: its files are being taken out
    int percent = 0;

    std::string message; ///< the last toast's text, for a place without toasts
    uint32_t messages = 0;

    int Pages() const { return total <= 0 ? 1 : (total + kPerPage - 1) / kPerPage; }
    bool operator==(const View&) const = default;
};

struct Folder {
    std::string path;
    bool below = false; ///< its subfolders are looked in too
};

struct Host {
    std::string version; ///< the program's, for the server's list of devices
    /// The games folders there are, and one more (its subfolders looked in). On the download thread.
    std::function<std::vector<Folder>()> folders;
    std::function<void(const std::string& path)> add_folder;
    std::function<void()> rescan;
};

/// Reads RomM.key (key_files.h: SetDataDir first) and starts the threads. Shutdown joins them.
void Init(Host host);
void Shutdown();
bool Running();

/// A toast for each message (nullptr: none). Called on the session's threads.
void SetToast(std::function<void(const std::string& text)> toast);
/// SteamGridDB's key as the player typed it, kept (key_files.h), and whether it was, said.
void AddCoverKey(const std::string& key);

void SetServer(const std::string& address); ///< and signs in; empty: forgets it
void ToggleSignIn();                        ///< or stops waiting for it
void SignOut();
void Browse(int console, int page, const std::string& search);
void Download(int index);
void CancelDownload();
View GetView();

/// "RomM.example.net" of an address.
std::string HostName(const std::string& address);

} // namespace PSXR::VR::Online::RomM
