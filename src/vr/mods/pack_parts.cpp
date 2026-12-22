// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/pack_parts.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include "common/atomic_file.h"
#include "pcsx2/GS/Renderers/HW/PsxrTextureParts.h"
#include "vr/covers/cover_png.h"
#include "vr/log.h"

namespace PSXR::VR::Mods::PackParts {

namespace fs = std::filesystem;

namespace {

constexpr const char* kFolder = "replacements";

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// The name without its extension, lower case; "" for a file the cores don't read.
std::string Stem(std::string_view file_name) {
    const std::string l = Lower(file_name);
    const auto dot = l.rfind('.');
    if (dot == std::string::npos) {
        return {};
    }
    const std::string ext = l.substr(dot + 1);
    for (const char* e : {"png", "dds", "ktx", "jpg", "webp"}) {
        if (ext == e) {
            return l.substr(0, dot);
        }
    }
    return {};
}

bool AllHex(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(),
                                     [](unsigned char c) { return std::isxdigit(c) != 0; });
}

void UseNames() {
    static const bool once = [] {
        P::HostNames names;
        names.is_texture = IsTexture;
        names.hash = NameHash;
        names.before = PsxrTextureParts::InWindowsOrder;
        P::SetHostNames(names);
        return true;
    }();
    (void)once;
}

std::string Load(const std::string& path) {
    std::ifstream in(fs::path(path), std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/// Azahar's PartPreview (frame_mods.cpp, with QImage there): the middle square of the picture, smooth,
/// the corners rounded.
Pack::Preview MakePreview(const std::string& path, int px, bool half_alpha) {
    const auto src = Covers::DecodePng(Load(path));
    if (!src || src->w <= 0 || src->h <= 0) {
        return {};
    }
    const int side = std::min(src->w, src->h);
    const int x0 = (src->w - side) / 2, y0 = (src->h - side) / 2;
    const float radius = px * 8.0f / 40.0f;
    auto out = std::make_shared<std::vector<uint8_t>>(static_cast<std::size_t>(px) * px * 4);
    for (int y = 0; y < px; y++) {
        for (int x = 0; x < px; x++) {
            const int ax = x * side / px, bx = std::max(ax + 1, (x + 1) * side / px);
            const int ay = y * side / px, by = std::max(ay + 1, (y + 1) * side / px);
            float sum[4] = {};
            for (int sy = ay; sy < by; sy++) {
                for (int sx = ax; sx < bx; sx++) {
                    const uint8_t* p =
                        &src->rgba[(static_cast<std::size_t>(y0 + sy) * src->w + x0 + sx) * 4];
                    const float a = std::min(1.0f, p[3] * (half_alpha ? 2.0f : 1.0f) / 255.0f);
                    for (int c = 0; c < 3; c++) {
                        sum[c] += p[c] * a;
                    }
                    sum[3] += a;
                }
            }
            // How much of the pixel is inside the rounded square
            const float dx = std::max({radius - (x + 0.5f), (x + 0.5f) - (px - radius), 0.0f});
            const float dy = std::max({radius - (y + 0.5f), (y + 0.5f) - (px - radius), 0.0f});
            const float inside = std::clamp(radius - std::sqrt(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f);
            uint8_t* q = &(*out)[(static_cast<std::size_t>(y) * px + x) * 4];
            for (int c = 0; c < 3; c++) {
                q[c] = sum[3] > 0.0f ? static_cast<uint8_t>(std::lround(sum[c] / sum[3])) : 0;
            }
            const float n = static_cast<float>((bx - ax) * (by - ay));
            q[3] = static_cast<uint8_t>(std::lround(255.0f * inside * sum[3] / n));
        }
    }
    return out;
}

std::string ListText(const P::Layout& layout, const P::State& state) {
    std::string out = std::string(PsxrTextureParts::kHeader) + "\n";
    for (const std::size_t i : P::Order(layout, state)) {
        const P::Group& g = layout.groups[i];
        for (const P::Part& p : g.parts) {
            out += (P::IsOn(layout, state, g, p) ? "+" : "-") + std::string(kFolder) + "/" + p.key + "\n";
        }
    }
    return out;
}

} // namespace

bool OfferedFor(const std::string& console) {
    return console == "PS2" || console == "PS1";
}

bool IsTexture(std::string_view file_name) {
    const std::string stem = Stem(file_name);
    if (stem.empty()) {
        return false;
    }
    if (stem.rfind("vram-write-", 0) == 0) { // DuckStation: vram-write-<128 bit hash>
        return stem.size() == 11 + 32 && AllHex(std::string_view(stem).substr(11));
    }
    // PCSX2: <hash>[-<clut hash>][-r<region>]-<bits>; a level of one ("-mip1") goes with its base
    const auto dash = stem.find('-');
    return dash != std::string::npos && dash <= 16 && AllHex(std::string_view(stem).substr(0, dash)) &&
           stem.find("-mip") == std::string::npos;
}

uint64_t NameHash(std::string_view file_name) {
    if (!IsTexture(file_name)) {
        return 0;
    }
    uint64_t h = 0xcbf29ce484222325ull; // FNV-1a
    for (const char c : Stem(file_name)) {
        h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
    }
    return h ? h : 1;
}

Pack Read(const std::string& pack, const std::string& original, bool previews, bool half_alpha) {
    UseNames();
    Pack r;
    const std::string dir = (fs::path(pack) / kFolder).string();
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        return r;
    }
    r.state = P::ReadState(pack);
    r.layout = previews ? P::Scan(dir, r.state.hints) : P::Build(P::ListFiles(dir), r.state.hints);
    if (!previews) {
        return r;
    }
    // An optimized copy has KTX files: the pictures come from the pack it was made from
    P::Layout from;
    const std::string from_dir = original.empty() ? "" : (fs::path(original) / kFolder).string();
    if (!from_dir.empty() && fs::is_directory(from_dir, ec)) {
        from = P::Scan(from_dir, r.state.hints);
    }
    for (const P::Group& g : r.layout.groups) {
        for (const P::Part& p : g.parts) {
            std::string path = p.preview;
            if (const P::Part* o = path.empty() ? from.FindPart(p.key) : nullptr) {
                path = o->preview;
            }
            if (path.empty()) {
                continue;
            }
            if (Pack::Preview px = MakePreview(path, kPreviewPx, half_alpha)) {
                r.previews[p.key] = std::move(px);
            }
        }
    }
    return r;
}

void SyncList(const std::string& pack, const P::Layout& layout, const P::State& state) {
    // Nothing chosen: no list, so the pack loads as it does without this page. Variants ("[Tag] Name") are
    // one of them from the start, as the page shows.
    const bool wanted = layout.PartCount() >= 2 &&
                        (state.set || std::any_of(layout.groups.begin(), layout.groups.end(), [](const P::Group& g) {
                             return g.kind == P::Kind::Choice;
                         }));
    const std::string path = (fs::path(pack) / PsxrTextureParts::kFile).string();
    std::error_code ec;
    if (!wanted) {
        fs::remove(path, ec);
        return;
    }
    const std::string text = ListText(layout, state);
    if (fs::exists(path, ec) && Load(path) == text) {
        return;
    }
    if (!Common::WriteFileAtomic(path, text)) {
        VR_LOG_WARNING("mods: texture parts: cannot write %s", path.c_str());
    }
}

bool Write(const std::string& pack, const P::Layout& layout, const P::State& state) {
    if (!P::WriteState(pack, state)) {
        return false;
    }
    SyncList(pack, layout, state);
    return true;
}

} // namespace PSXR::VR::Mods::PackParts
