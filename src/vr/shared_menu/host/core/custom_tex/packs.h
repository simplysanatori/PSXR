// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: what Azahar's core/custom_tex/layers.* reads of its packs.h (c00087c07): the packs of a
// game and the link to the one on top. PSXR's packs are vr/mods/textures.h's; src/vr/mods/
// pack_layers.cpp has these functions on them. A game is the folder its core reads
// (Paths::load_dir, Tex::Place::Load), not a title ID, which is 0 everywhere.

#pragma once

#include <filesystem>
#include <string>
#include <vector>
#include "common/common_types.h"

namespace CustomTex {

struct Paths {
    std::string load_dir; ///< <textures>/<GAME>
};

struct Pack {
    std::string id;   ///< its folder's canonical path
    std::string name; ///< the catalogue's name, else the folder's
    std::string path;
    bool active = false;
};

struct Result {
    bool ok = false;
    std::string error;
    std::string backed_up; ///< where a real folder found at the load place went
};

inline std::string TitleFolder(u64) {
    return {};
}
inline std::filesystem::path LoadFolder(const Paths& paths, u64) {
    return paths.load_dir;
}
std::vector<Pack> ListPacks(const Paths& paths, u64 title_id);
Result Activate(const Paths& paths, u64 title_id, const Pack& pack);
Result Deactivate(const Paths& paths, u64 title_id);

} // namespace CustomTex
