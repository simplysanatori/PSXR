// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/optimize_packs.h"

#include <filesystem>
#include <map>
#include <set>
#include <system_error>
#include <utility>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "core/custom_tex/optimize.h"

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
    return console == "PS2";
}

bool InLibrary(const Tex::Place& place, const Tex::Pack& pack) {
    std::error_code ec;
    if (pack.path.empty() || fs::is_symlink(fs::symlink_status(pack.path, ec))) {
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
