// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: what Azahar's core/custom_tex/layers.cpp reads of its download.h (c00087c07): a pack's
// catalogue id (PSXR's marker, vr/mods/textures.h) and the pack its catalogue entry goes on top of.
// ps-game-fixes has no "layer_on" yet; a pack's own pack.json may say it.

#pragma once

#include <optional>
#include <string>

namespace CustomTex::Download {

struct Entry {
    std::string layer_on;
};
struct Catalog {
    const Entry* Find(const std::string&) const {
        return nullptr;
    }
};
inline Catalog DefaultCatalog() {
    return {};
}
std::optional<std::string> MarkerId(const std::string& pack);

} // namespace CustomTex::Download
