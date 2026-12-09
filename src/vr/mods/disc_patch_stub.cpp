// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: disc_patch.h until the appliers are written (Detect, FromName and Patchable are
// final; Apply and Remove say Unsupported).

#include "vr/mods/disc_patch.h"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace PSXR::VR::Mods::DiscPatch {

namespace {

std::string LowerExt(const std::string& path) {
    const auto dot = path.rfind('.');
    std::string ext = dot == std::string::npos ? std::string{} : path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

} // namespace

Format Detect(const std::string& patch_path) {
    unsigned char h[8] = {};
    std::ifstream in(patch_path, std::ios::binary);
    in.read(reinterpret_cast<char*>(h), sizeof(h));
    const auto n = in.gcount();
    if (n >= 4 && h[0] == 'T' && h[1] == 'K' && h[2] == 'P' && h[3] == 'B') {
        return Format::Tkpb;
    }
    if (n >= 5 && h[0] == 'P' && h[1] == 'A' && h[2] == 'T' && h[3] == 'C' && h[4] == 'H') {
        return Format::Ips;
    }
    if (n >= 4 && h[0] == 'B' && h[1] == 'P' && h[2] == 'S' && h[3] == '1') {
        return Format::Bps;
    }
    if (n >= 3 && h[0] == 'P' && h[1] == 'P' && h[2] == 'F') {
        return Format::Ppf;
    }
    if (n >= 3 && h[0] == 0xD6 && h[1] == 0xC3 && h[2] == 0xC4) {
        return Format::Xdelta;
    }
    return Format::Unknown;
}

Format FromName(const std::string& name) {
    if (name == "tkp") {
        return Format::Tkpb;
    }
    if (name == "ips") {
        return Format::Ips;
    }
    if (name == "bps") {
        return Format::Bps;
    }
    if (name == "ppf") {
        return Format::Ppf;
    }
    if (name == "xdelta") {
        return Format::Xdelta;
    }
    return Format::Unknown;
}

bool Patchable(const std::string& game_path) {
    const std::string ext = LowerExt(game_path);
    return ext == "cue" || ext == "bin" || ext == "iso" || ext == "img";
}

Result Apply(const Image&, const std::string&, Format, const std::string&, const Progress&,
             const std::atomic_bool*) {
    return {Result::Status::Unsupported, "Not Built Yet"};
}

Result Remove(const Image&, const std::string&, const Progress&, const std::atomic_bool*) {
    return {Result::Status::Unsupported, "Not Built Yet"};
}

} // namespace PSXR::VR::Mods::DiscPatch
