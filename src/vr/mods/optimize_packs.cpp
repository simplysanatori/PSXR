// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/optimize_packs.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <system_error>
#include <utility>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "common/folder_link.h"
#include "core/custom_tex/optimize.h"
#include "vr/mods/pack_parts.h"

namespace PSXR::VR::Mods::Optimize {

namespace fs = std::filesystem;
namespace CO = CustomTex::Optimize;

std::string Canon(const std::string& path) {
    if (path.empty()) {
        return {};
    }
    std::error_code ec;
    const fs::path c = fs::weakly_canonical(path, ec);
    return (ec ? fs::path(path) : c).generic_string();
}

namespace {
/// The converter's rule (convert.cpp: a ".png" name), its own *.part files left out.
bool IsPngName(const std::string& name) {
    return name.size() > 4 && name.compare(name.size() - 4, 4, ".png") == 0;
}
} // namespace

bool HasPng(const std::string& folder) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::follow_directory_symlink, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (IsPngName(it->path().filename().string())) {
            std::error_code fec;
            if (it->is_regular_file(fec)) {
                return true;
            }
        }
    }
    return false;
}

std::vector<PackRow> PackRows(const std::vector<Tex::Pack>& packs) {
    std::map<std::string, std::size_t> index;
    for (std::size_t i = 0; i < packs.size(); i++) {
        index.emplace(packs[i].id, i);
    }
    // Layers::Game's partners (both ways), copies (complete, of the original as it is) and stale
    // copies (of a previous version: a pair that is off shows the original)
    std::map<std::string, std::string> partners;
    std::set<std::string> copies, stale;
    for (const Tex::Pack& p : packs) {
        if (!p.optimized) {
            continue;
        }
        (CO::IsStale(p.path) ? stale : copies).insert(p.id);
        if (const auto source = CO::SourceOf(p.path)) {
            const std::string s = Canon(*source);
            if (index.count(s) != 0 && s != p.id) {
                partners[p.id] = s;
                partners[s] = p.id;
            }
        }
    }
    std::vector<PackRow> rows;
    std::vector<bool> done(packs.size(), false);
    for (std::size_t i = 0; i < packs.size(); i++) {
        if (done[i]) {
            continue;
        }
        done[i] = true;
        PackRow r;
        r.shown = i;
        r.on = packs[i].active;
        if (const auto p = partners.find(packs[i].id); p != partners.end()) {
            if (const auto o = index.find(p->second); o != index.end() && !done[o->second]) {
                const std::size_t j = o->second;
                done[j] = true;
                const bool j_on = packs[j].active;
                // The one in use; neither: the optimized copy
                const bool show_j = j_on ? !r.on || copies.count(packs[j].id) != 0
                                         : !r.on && (copies.count(packs[j].id) != 0 ||
                                                     stale.count(packs[i].id) != 0);
                r.other = show_j ? i : j;
                r.shown = show_j ? j : i;
                r.on = r.on || j_on;
            }
        }
        rows.push_back(r);
    }
    return rows;
}

bool OfferedFor(const std::string& console) {
    return console == "PS2" || console == "PS1" || console == "PSP";
}

bool InLibrary(const Tex::Place& place, const Tex::Pack& pack) {
    std::error_code ec;
    if (pack.path.empty() || Common::FS::IsLink(pack.path, ec)) {
        return false;
    }
    const fs::path real = fs::weakly_canonical(pack.path, ec);
    if (ec) {
        return false;
    }
    const fs::path library = fs::weakly_canonical(place.Library(), ec);
    return !ec && real.parent_path() == library;
}

CustomTex::Convert::Request Pcsx2Request(const std::string& png) {
    CustomTex::Convert::Request r;
    r.pack = png;
    r.flip_default = false;
    r.form.orientation = true;
    r.form.max_levels = 7; // GSTextureKTX.h MAX_MIP_LEVELS: the PS2's base and six mips
    r.form.opaque_alpha = 0x80;
    r.form.rgb_only = true;
    return r;
}

std::string KeepPs1Png(const uint8_t* png, const uint8_t* copy, uint32_t width, uint32_t height) {
    const std::size_t texels = static_cast<std::size_t>(width) * height;
    if (copy == nullptr) {
        if (std::min(width, height) <= 16) {
            return "small enough to be a palette";
        }
        // DuckStation's VRAMRGBA5551ToRGBA8888: the 32 values a channel of a dump has
        static const std::array<bool, 256> ps1_level = [] {
            std::array<bool, 256> levels{};
            for (unsigned c = 0; c < 32; c++) {
                levels[(c * 527u + 23u) >> 6] = true;
            }
            return levels;
        }();
        for (std::size_t i = 0; i < texels; i++) {
            const uint8_t* t = png + i * 4;
            if (!ps1_level[t[0]] || !ps1_level[t[1]] || !ps1_level[t[2]] || (t[3] != 0 && t[3] != 255)) {
                return {};
            }
        }
        return "the game's own pixels, which can be palette indices";
    }
    // What the PS1 makes of a texel: nothing (all zero), no mask bit, some alpha, semi-transparent
    const auto kind = [](const uint8_t* t) {
        return (t[0] | t[1] | t[2] | t[3]) == 0 ? 0 : t[3] == 0 ? 1 : t[3] < 128 ? 2 : 3;
    };
    for (uint32_t y = 0; y < height; y++) {
        for (uint32_t x = 0; x < width; x++) {
            const std::size_t at = (static_cast<std::size_t>(y) * width + x) * 4;
            const int is = kind(copy + at);
            if (is == kind(png + at)) {
                continue;
            }
            bool beside = false;
            for (uint32_t v = y > 0 ? y - 1 : 0; v <= std::min(y + 1, height - 1) && !beside; v++) {
                for (uint32_t u = x > 0 ? x - 1 : 0; u <= std::min(x + 1, width - 1) && !beside; u++) {
                    beside = is == kind(png + (static_cast<std::size_t>(v) * width + u) * 4);
                }
            }
            if (!beside) {
                return "its transparency would change";
            }
        }
    }
    return {};
}

CustomTex::Convert::Request Ps1Request(const std::string& png) {
    CustomTex::Convert::Request r;
    r.pack = png;
    r.flip_default = false;
    r.form.orientation = true;
    r.form.max_levels = 1;
    r.form.keep_png = KeepPs1Png;
    return r;
}

std::string KeepPspPng(const std::string& path, bool indexed) {
    std::ifstream in(fs::path(path), std::ios::binary);
    const auto be = [](const uint8_t* b) {
        return (uint32_t{b[0]} << 24) | (uint32_t{b[1]} << 16) | (uint32_t{b[2]} << 8) | b[3];
    };
    uint8_t head[33] = {}; // the signature and IHDR
    if (!in.read(reinterpret_cast<char*>(head), sizeof(head))) {
        return {}; // (the converter says what is wrong with it)
    }
    const uint8_t depth = head[24], type = head[25];
    if (depth == 16) {
        return "16 bits a channel";
    }
    if (indexed && (type == 0 || type == 3)) {
        return "may hold palette indices ([indexed])";
    }
    // The chunks before the picture
    for (uint8_t chunk[8]; in.read(reinterpret_cast<char*>(chunk), sizeof(chunk));) {
        const uint32_t size = be(chunk);
        const auto is = [&chunk](const char* name) { return std::memcmp(chunk + 4, name, 4) == 0; };
        if (is("IDAT") || is("IEND") || is("sRGB")) {
            break;
        }
        if (is("gAMA") && size == 4) {
            uint8_t gamma[4] = {};
            in.read(reinterpret_cast<char*>(gamma), sizeof(gamma));
            // libpng's png_gamma_significant, against sRGB's 1/2.2
            const double product = be(gamma) / 100000.0 * 2.2;
            return product < 0.95 || product > 1.05 ? "a gamma of its own" : "";
        }
        in.seekg(static_cast<std::streamoff>(size) + 4, std::ios::cur);
    }
    return {};
}

CustomTex::Convert::Request PspRequest(const std::string& png) {
    CustomTex::Convert::Request r;
    r.pack = png;
    r.flip_default = false;
    r.form.orientation = true;
    r.form.max_levels = 1;
    r.form.keep_file = [indexed = PackParts::HasIndexed(png)](const std::string& path) {
        return KeepPspPng(path, indexed);
    };
    return r;
}

CustomTex::Convert::Request RequestFor(const std::string& console, const std::string& png) {
    return console == "PS1" ? Ps1Request(png) : console == "PSP" ? PspRequest(png) : Pcsx2Request(png);
}

Menu::PackOptimize OptimizeRow(const RowInput& in) {
    Menu::PackOptimize row;
    if (in.page == nullptr) {
        return row;
    }
    const CO::Pair pair = CO::PairOf(in.page->path, in.page_png);
    const std::string png = Canon(pair.png), copy = Canon(pair.optimized);
    if (png.empty() && copy.empty()) {
        return row;
    }
    // The one of the pair that is on (PSXR switches at once: no switch waits for the next start)
    std::string chosen;
    for (const Tex::Pack& p : in.packs) {
        if (p.active && (p.id == png || p.id == copy || Canon(p.path) == png || Canon(p.path) == copy)) {
            chosen = Canon(p.path);
        }
    }
    const auto size_of = [&in](const std::string& path) {
        return in.size_of ? in.size_of(path) : std::string{};
    };
    const bool page_is_copy = !copy.empty() && Canon(in.page->path) == copy;
    if (!png.empty() && in.converting == png) {
        row = in.progress;
        row.state = Menu::OptimizeState::Converting;
    } else if (!png.empty() && in.checking == png) {
        row.state = Menu::OptimizeState::Checking;
    } else if (!copy.empty() && (chosen == copy || (page_is_copy && chosen != png))) {
        row.state = Menu::OptimizeState::Optimized;
        row.size_text = size_of(copy);
        // Remove Original, unless the game reads it now
        row.original_removed = png.empty();
        if (!png.empty()) {
            row.original_size = size_of(png);
            row.can_remove = Canon(in.active_link) != png;
        }
        return row;
    } else if (const auto it = in.states.find(png); !png.empty() && it != in.states.end()) {
        row = it->second;
    } else if (!png.empty()) {
        row.state = Menu::OptimizeState::Png;
    } else {
        return row; // an optimized copy whose original is gone, not chosen: nothing to switch to
    }
    row.size_text = size_of(png);
    row.stale = !copy.empty() && CO::IsStale(copy);
    return row;
}

uint64_t FolderBytes(const std::string& folder) {
    uint64_t total = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (it->is_regular_file(fec) && !it->is_symlink(fec)) {
            total += it->file_size(fec);
        }
    }
    return total;
}

uint64_t PngBytes(const std::string& folder) {
    uint64_t total = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::follow_directory_symlink, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (IsPngName(it->path().filename().string()) && it->is_regular_file(fec)) {
            total += it->file_size(fec);
        }
    }
    return total;
}

uint64_t FreedBytes(const std::string& original, const std::string& copy) {
#ifdef _WIN32
    (void)copy;
    return FolderBytes(original);
#else
    std::set<std::pair<dev_t, ino_t>> shared;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(copy, ec), end; !ec && it != end; it.increment(ec)) {
        struct stat st {};
        if (::lstat(it->path().c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink > 1) {
            shared.insert({st.st_dev, st.st_ino});
        }
    }
    uint64_t total = 0;
    for (fs::recursive_directory_iterator it(original, ec), end; !ec && it != end; it.increment(ec)) {
        struct stat st {};
        if (::lstat(it->path().c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
            shared.count({st.st_dev, st.st_ino}) == 0) {
            total += static_cast<uint64_t>(st.st_size);
        }
    }
    return total;
#endif
}

} // namespace PSXR::VR::Mods::Optimize
