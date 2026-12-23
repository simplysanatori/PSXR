// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR covers: SteamGridDB with the player's own key, for the box art libretro-thumbnails lacks
// (Boto VR's UICommon/GameCovers.cpp StoreGridCover and PickGrid, 9c1a1418ce). No key: nothing is
// asked. PNG only, as the reader is. The feed's thread only.

#pragma once

#include <chrono>
#include <ctime>
#include <string>
#include <vector>

#include "OnlineLibrary/SteamGridDB.h"
#include "vr/covers/frame_covers.h"

namespace PSXR::VR::Covers {

/// The PNGs among them, the best style first (Boto's PickGrid takes the first).
std::vector<OnlineLibrary::SteamGridDB::Grid>
RankGrids(const std::vector<OnlineLibrary::SteamGridDB::Grid>& grids);

class GridCovers {
public:
    explicit GridCovers(OnlineLibrary::HttpFn http);

    /// Looks for the game's box art and keeps it. Failed: SteamGridDB is left alone for a while
    /// (a wrong key, too many requests, no connection), another key asks at once.
    Outcome Download(Library& library, const Game& game, const std::string& key, std::time_t now);
    /// The key was refused since the last call (said once for a key).
    bool TakeRefused();

private:
    OnlineLibrary::HttpFn http;
    std::string key_used;
    std::chrono::steady_clock::time_point down_until{};
    bool refused = false;
};

} // namespace PSXR::VR::Covers
