// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-optimize: Optimize for Frame's PSXR side. The work is Azahar VR's (src/vr_shared/core/
// custom_tex: the converter, convert.h, and the pair's rules, optimize.h, at c00087c07); the mods
// service runs it as Azahar's citra_qt/frame_mods_optimize.cpp does (mods_service.cpp, function by
// function). This file is what Azahar's packs.cpp and layers.cpp tell frame_mods_optimize.cpp, for
// PSXR's library (textures.h), and the converter's request for the cores that read the copies:
// - a pack's format (CustomTex::Format::Png): it has a PNG texture;
// - one row a pair (Layers::PackRows), by the packs' `active`;
// - where it is offered: PS2, PS1 and PSP (PCSX2 and our DuckStation and PPSSPP cores read the
//   copies), and only a pack whose folder is in the library (the copy goes beside it);
// - the PS2's request: rows top first, KTXorientation, 7 levels at most, an RGB PNG's alpha 0x80 and
//   other PNG types kept as PNG, as PCSX2's own PNG and KTX readers take them;
// - the PS1's: rows top first, KTXorientation, one level, and the PNG kept where a lossy copy would
//   change what the PS1 makes of it (Ps1Request);
// - the PSP's: the same form; the copy has the pack's textures.ini as it is, and the core reads foo.ktx
//   where that names foo.png (PspRequest);
// - the pack page's row (UpdateOptimizeRow), from what the service knows.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/custom_tex/convert.h"
#include "frame_xr/menu/mods_segments.h"
#include "vr/mods/textures.h"

namespace PSXR::VR::Mods::Optimize {

namespace Menu = FrameXr::Menu;

/// Azahar's CustomTex::Format::Png: the pack holds a .png texture (a pack of DDS files only, or an
/// optimized copy that kept none, is not one: its files go to the GPU as they are).
bool HasPng(const std::string& folder);

/// Layers::PackRows by the packs' `active`: one row a pack, and a pair (an optimized copy
/// and the pack its marker names, both listed) one row, where its first copy is. The row shows the
/// one in use, else the optimized copy; `on` when either is in use.
struct PackRow {
    std::size_t shown = 0;
    std::optional<std::size_t> other;
    bool on = false;
    bool operator==(const PackRow&) const = default;
};
std::vector<PackRow> PackRows(const std::vector<Tex::Pack>& packs);

/// Optimize for Frame is offered for the console's packs (their cores read ASTC KTX files).
bool OfferedFor(const std::string& console);
/// The pack's real folder is in the game's library (Place::Library), not the emulator's own folder:
/// the copy "<pack>-astc4x4" goes beside it, where Remove Original may delete the original.
bool InLibrary(const Tex::Place& place, const Tex::Pack& pack);

/// The converter's request for a PNG pack PCSX2 reads (GSTextureReplacementLoaders.cpp): no flip
/// (PS2 packs have no pack.json; PCSX2's KTX reader wants "S=r,T=d"), the orientation key, at most
/// the PS2's 7 levels, an 8-bit RGB PNG's alpha 0x80 (PCSX2's PNG reader makes it opaque so) and
/// any other PNG type (palette, grey, 16-bit) kept as PNG, which PCSX2 reads as it always has.
CustomTex::Convert::Request Pcsx2Request(const std::string& png);

/// The converter's request for a PNG pack DuckStation reads (the core's psxr_ktx.h). It draws a
/// replacement into the PS1's video memory: one level, an RGB PNG's alpha 255 as its own reader has
/// it, every PNG type. KeepPs1Png says which stay PNG.
CustomTex::Convert::Request Ps1Request(const std::string& png);

/// Why a PS1 texture stays a PNG ("" for ASTC), for KtxForm::keep_png. In video memory all zero is
/// transparent, alpha is the mask and semi-transparency bit, and a texel can be four palette indices
/// or a palette's colour. So these stay: a picture only of the PS1's own 15-bit colours (a dump, which
/// may hold indices), a strip no more than 16 texels wide or high (palettes), and one whose copy has a
/// texel that reads as neither the PNG's there nor one right beside it.
std::string KeepPs1Png(const uint8_t* png, const uint8_t* copy, uint32_t width, uint32_t height);

/// The converter's request for a PNG pack PPSSPP reads (the core's PsxrKtx.h): one level (a pack's own
/// smaller levels are PNGs of their own, each its own file in the copy too), an RGB PNG's alpha 255.
/// KeepPspPng says which stay PNG.
CustomTex::Convert::Request PspRequest(const std::string& png);

/// Why a PSP texture stays a PNG ("" for ASTC), for KtxForm::keep_file: PPSSPP reads it with libpng's
/// simplified API, which takes 16 bits as linear light and applies a gAMA other than sRGB's; `indexed`
/// (the pack has a texture in textures.ini's [indexed]): a palette or grey PNG may hold palette indices.
std::string KeepPspPng(const std::string& path, bool indexed);

/// The request for the console's packs.
CustomTex::Convert::Request RequestFor(const std::string& console, const std::string& png);

/// What UpdateOptimizeRow reads of the service, for the pack page's `page` pack.
struct RowInput {
    const Tex::Pack* page = nullptr;
    bool page_png = false;           ///< HasPng(page): Azahar's page->format == Format::Png
    std::vector<Tex::Pack> packs;
    std::string converting;          ///< optimize_png: the PNG pack converting now ("" none)
    Menu::PackOptimize progress;     ///< optimize_progress
    std::string checking;            ///< optimize_checking: its estimate runs
    std::map<std::string, Menu::PackOptimize> states; ///< optimize_states: Stopped, Failed
    std::string active_link;         ///< ActiveLink(): what the running game reads
    std::function<std::string(const std::string&)> size_of; ///< PackSizeText
};
/// frame_mods_optimize.cpp UpdateOptimizeRow, with no waiting switch (PSXR switches at once).
Menu::PackOptimize OptimizeRow(const RowInput& in);

/// Paths compare as the packs' ids do (Tex::Pack::id is the canonical path).
std::string Canon(const std::string& path);

/// The folder's size, every file (links not followed); 0 when it is gone.
uint64_t FolderBytes(const std::string& folder);

/// The bytes of the folder's PNG files (a PCSX2 pack mixes them with DDS, which Optimize leaves as
/// they are): what Azahar's nudge measures, its packs being PNG only.
uint64_t PngBytes(const std::string& folder);

/// What Remove Original frees: the original's files the copy does not share. The copy hard-links what it
/// does not convert (a PCSX2 pack's DDS), and those stay on the drive. Where files have no identity to
/// compare (not POSIX), every file of the original.
uint64_t FreedBytes(const std::string& original, const std::string& copy);

} // namespace PSXR::VR::Mods::Optimize
