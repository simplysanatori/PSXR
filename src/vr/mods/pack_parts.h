// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// A texture pack's parts and their order. The rules, the saved choices and the texts are Azahar VR's
// (src/vr_shared/core/custom_tex/parts.h; the page is citra_qt/frame_mods.cpp's, ported in
// mods_service.cpp). This file is what differs here:
// - the texture files' names (PCSX2's and DuckStation's, vr_shared patch 0080);
// - the textures are in the pack's replacements/, so the parts are its folders;
// - the default order is the one PCSX2 finds the folders in, which is what an untouched pack loads;
// - the cores read a plain list (PsxrTextureParts.h) made from the choices.
// PPSSPP's packs have no replacements/ and their files have any name: textures.ini says which file is which
// texture's. Files() lists those textures as files named after their hash, in the folders the pack's own files
// are in, so the parts are those folders and two parts with one texture show it as on the other consoles.

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/custom_tex/parts.h"

namespace PSXR::VR::Mods::PackParts {

namespace P = CustomTex::Parts;

/// The console's core reads the list.
bool OfferedFor(const std::string& console);
bool IsTexture(std::string_view file_name);
/// The same for two files the core takes for one texture.
uint64_t NameHash(std::string_view file_name);

/// The pack's textures, by their paths from the folder its parts are in.
std::vector<P::File> Files(const std::string& pack);
/// PPSSPP: textures.ini, or the game's own ini it names, has a texture in [indexed].
bool HasIndexed(const std::string& pack);
/// Azahar's Parts::Build with these names.
P::Layout Build(const std::vector<P::File>& files, const P::Hints& hints);
/// What comes before a part's folder in the core's lists: "replacements/", or nothing (PPSSPP).
std::string CoreFolder(const std::string& pack);

struct Pack {
    P::Layout layout;
    P::State state;
    using Preview = std::shared_ptr<const std::vector<uint8_t>>;
    std::map<std::string, Preview> previews; ///< by part key, kPreviewPx square RGBA
};
constexpr int kPreviewPx = 96;

/// `original`: the pack an optimized copy was made from ("" none), for its previews. `half_alpha`:
/// the PS2's textures, 0x80 opaque.
Pack Read(const std::string& pack, const std::string& original, bool previews, bool half_alpha);
/// Saves the choices in the pack and the list the core reads.
bool Write(const std::string& pack, const P::Layout& layout, const P::State& state);
/// The list as the pack's saved choices want it: made, changed or (nothing chosen) removed.
void SyncList(const std::string& pack, const P::Layout& layout, const P::State& state);

} // namespace PSXR::VR::Mods::PackParts
