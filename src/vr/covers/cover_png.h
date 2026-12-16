// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR covers: a PNG read into straight RGBA8 (the Games tab's GameIcon), with zlib only: the
// covers are libretro-thumbnails' PNGs (8-bit grey, RGB, palette or RGBA, not interlaced).
// Azahar VR reads them with Qt's QImage; PSXR's menu has no Qt on the Frame or Android.

#pragma once

#include <optional>
#include <string_view>

#include "frame_xr/menu/games_snapshot.h"

namespace PSXR::VR::Covers {

/// nullopt for anything else (an interlaced or 16-bit PNG, a JPEG, a damaged file).
std::optional<FrameXr::Menu::GameIcon> DecodePng(std::string_view bytes);

} // namespace PSXR::VR::Covers
