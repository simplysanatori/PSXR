// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online: a game of several files (a .cue and its tracks, a .m3u and its discs) from the one
// zip RomM sends it as, or a game the player keeps in a .zip or .7z, into the games folder. Nothing
// outside the target, nothing overwritten, all of it or nothing.

#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace PSXR::VR::Online {

/// A file the emulators open by itself.
bool IsPlayableFile(const std::string& file_name);

/// An archive this build unpacks (.zip; .7z where it has libarchive), by its name.
bool IsGameArchive(const std::string& file_name);

struct GameSet {
    std::string archive;
    std::string work;   ///< an own folder on the target's drive; `work`/files is made and removed
    std::string target; ///< the game's own folder, new; with `flat`, a folder that is there
    bool flat = false;  ///< the games folder's subfolders are not looked in: the files go beside it
    uint64_t max_bytes = 0;
    /// The names the server listed. A playlist that is not among them is the server's own: it
    /// names every file, tracks too, so it is brought down to the discs.
    std::vector<std::string> listed;
    bool own_playlists = false; ///< the player's own archive: every playlist in it stays as it is
};

enum class SetResult { Installed, Cancelled, Disk, Exists, Unusable };

SetResult InstallGameSet(const GameSet& set, const std::atomic_bool* cancel,
                         std::atomic_int* percent);

} // namespace PSXR::VR::Online
