// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR achievements: the hash RetroAchievements knows a game by (rcheevos rhash/hash_disc.c's
// rc_hash_psx, rc_hash_ps2 and rc_hash_psp, 12.x), over PSXR's own disc readers. rcheevos' file isn't
// in 3rdparty/rcheevos, and it reads no .chd or .cso.

#pragma once

#include <string>

namespace PSXR::VR::Achievements {

enum class Console { PS1, PS2, PSP };

/// 32 hex digits; "" when there is none, and `why` says so (no path in it). Reads up to 64 MB.
std::string GameHash(Console console, const std::string& game_path, std::string* why);

} // namespace PSXR::VR::Achievements
