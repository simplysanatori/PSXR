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

/// The same game in every region. The last three: 16 scenes of 8 games replayed on the Frame at 2x, flat
/// and Geometry 3D, 60 loops, two rounds (notes/handoff/perf.md). Left out, 7% or less: Shadow of the
/// Colossus, Budokai Tenkaichi 3, Valkyrie Profile 2; 0 to 11%: Star Ocean 3; none: NFS Underground 2.
constexpr std::array<std::string_view, 28> kGames{
    // Dragon Quest VIII: Asia, Europe, Japan (first print, Ultimate Hits), USA and its demo.
    "SCAJ-20110", "SLES-53974", "SLPM-65888", "SLPM-66481", "SLUS-21207", "SLUS-29157",
    // Rogue Galaxy, 17 to 23% less GPU time: Asia, Europe, Korea, Japan (first print, Director's Cut,
    // the Best), USA and its demo.
    "SCAJ-20162", "SCES-54552", "SCKA-30005", "SCPS-15102", "SCPS-17013", "SCPS-19254", "SCUS-97490",
    "SCUS-97572",
    // Persona 3 FES, 8 to 27%: Korea (three), Europe, Japan (four), USA and its demo.
    "SCKA-20109", "SCKA-20112", "SCKA-20126", "SLES-55354", "SLPM-66689", "SLPM-66690", "SLPM-74277",
    "SLPM-83770", "SLUS-21621", "SLUS-28068",
    // Tales of the Abyss, 8 to 33%: Asia, Japan (first print, the Best), USA.
    "SCAJ-20163", "SLPS-25586", "SLPS-73252", "SLUS-21386"};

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
