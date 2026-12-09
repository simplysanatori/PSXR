// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR libretro: disc control for a game of several discs (RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, the
// plain interface where the frontend is older). The discs are DuckStation's playlist (an .m3u's entries, its
// sub-images); opening the tray takes the disc out (the game sees the lid open), closing it puts the chosen one in.

#pragma once

#include "libretro.h"

#include "common/types.h"

#include <memory>
#include <string>

class CDImage;

namespace PSXRDisc {

/// retro_load_game: the game's path and its disc, opened to check it (kept to answer before the system boots), and
/// the interface given to the frontend.
void OnLoadGame(retro_environment_t environment, const std::string& path, std::unique_ptr<CDImage> disc);
/// The playlist entry to boot from (set_initial_image, 0 otherwise).
unsigned BootIndex();
/// The system booted: the checked disc isn't needed any more.
void OnBooted();
/// The libretro state's header: which disc is in (or chosen while the tray is open), and whether the tray is open.
size_t StateHeaderSize();
void WriteStateHeader(u8* dst);
/// Before the raw state loads: puts the state's disc in (or holds it out with the tray open). Returns the header's
/// size, 0 for a state without one.
size_t ReadStateHeader(const u8* src, size_t size);
/// A state was loaded: its disc is in the drive (or the tray is open when it was saved so).
void OnStateLoaded();
/// After each retro_run: a log line a while after the tray shut (what the game did with the drive).
void AfterFrame();
/// retro_unload_game.
void Reset();

} // namespace PSXRDisc
