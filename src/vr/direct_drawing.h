// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: direct drawing for the PS2 games it was measured to help. The Frame's driver (Turnip) draws
// a render pass in tiles or straight to memory, and picks by itself. In Dragon Quest VIII it often
// picks tiles where straight is quicker (Geometry 3D at 2x: 13 to 14 ms of GPU time a picture, 9 to
// 10 straight; two scenes replayed on the Frame, notes/handoff/perf.md). The driver has a debug
// option for it, "sysmem", and one of those it lets change while it runs: it watches the file
// TU_DEBUG_FILE names (Mesa's docs/drivers/freedreno.rst, "Runtime toggling").
// - steam-frame/psxr.sh names the file, empties it at each start (the driver also reads it when it
//   starts, so one a crash left would hold for every game) and leaves it out for DIRECT_DRAWING=0.
//   Without the variable (the PC, Quest) nothing is written.
// - It is the whole program's: while such a game runs, the headset's own passes are drawn straight
//   too. So it is on for these games only, and off again when the game goes.

#pragma once

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <string_view>

namespace PSXR::VR::DirectDrawing {

constexpr const char* kFileVariable = "TU_DEBUG_FILE";

/// Dragon Quest VIII: Asia, Europe, Japan (first print, Ultimate Hits), USA and its demo.
constexpr std::array<std::string_view, 6> kGames{"SCAJ-20110", "SLES-53974", "SLPM-65888",
                                                 "SLPM-66481", "SLUS-21207", "SLUS-29157"};

constexpr bool HelpsGame(std::string_view serial) {
    return std::find(kGames.begin(), kGames.end(), serial) != kGames.end();
}

/// What the driver's file holds for a game ("" for none).
constexpr const char* FileText(std::string_view serial) {
    return HelpsGame(serial) ? "sysmem\n" : "";
}

/// Writes the file for the game that runs now. False: it could not be written. The file stays the
/// same one (no rename): the driver watches it.
inline bool Write(const std::string& file, std::string_view serial) {
    std::FILE* f = std::fopen(file.c_str(), "wb");
    if (f == nullptr) {
        return false;
    }
    const bool written = std::fputs(FileText(serial), f) >= 0;
    return std::fclose(f) == 0 && written;
}

} // namespace PSXR::VR::DirectDrawing
