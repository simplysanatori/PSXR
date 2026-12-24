// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: the serial of a game in a .chd (directly, or the first disc of an .m3u or .cue that
// leads to one). The shell keys such a game by its file name (disc_id.h reads no compressed
// sectors), but the catalogue and the cores' texture folders go by the disc's own id: DuckStation
// names its folder after SYSTEM.CNF's serial, PPSSPP after PARAM.SFO's DISC_ID. libchdr gives the
// sectors (CD: raw 2352-byte frames, Mode 1 or Mode 2; DVD: 2048 bytes), disc_id.h's ISO9660 walk
// the serial.

#pragma once

#include <memory>
#include <string>

#include "vr/shell/disc_id.h"

namespace PSXR::VR::Mods {

/// "SCUS-94900", "NPUH-10125"; "" when the game isn't a CHD or its disc names no serial (`how`,
/// may be null, says why, for the log).
std::string ChdSerial(const std::string& game_path, std::string* how = nullptr);

/// PSXR achievements: a .chd's sectors; null: none there, `why` says so.
std::unique_ptr<Games::DiscSectors> OpenChdSectors(const std::string& path, std::string* why);

} // namespace PSXR::VR::Mods
