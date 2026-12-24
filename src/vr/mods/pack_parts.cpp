// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/pack_parts.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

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

// ---- PPSSPP's textures.ini ----

constexpr const char* kIni = "textures.ini";
constexpr const char* kIniTexture = "psp-"; ///< Files()' names: this, the texture's 24 digits, the extension
constexpr uint64_t kPreviewBytes = 1536 * 1024;

std::string_view Strip(std::string_view s) {
    while (!s.empty() && static_cast<unsigned char>(s.front()) <= ' ') {
        s.remove_prefix(1);
    }
    while (!s.empty() && static_cast<unsigned char>(s.back()) <= ' ') {
        s.remove_suffix(1);
    }
    return s;
}

/// A line's key and value as PPSSPP reads them (Common/Data/Format/IniFile.cpp ParseLine): a "#" starts a
/// comment unless it is "\\#" or the value is in quotes, spaces and quotes around the value go.
bool IniLine(std::string_view line, std::string& key, std::string& value) {
    line = Strip(line);
    if (line.size() < 2 || line[0] == ';' || line[0] == '#') {
        return false;
    }
    const auto take = [&line](std::size_t& at, char end, std::string& out) {
        for (out.clear(); at < line.size(); at++) {
            if (line[at] == '#') {
                if (out.empty() || out.back() != '\\') {
                    return false;
                }
                out.back() = '#';
            } else if (line[at] == end) {
                at++;
                return true;
            } else {
                out += line[at];
            }
        }
        return false;
    };
    std::size_t at = 0;
    if (!take(at, '=', key)) {
        return false;
    }
    key = std::string(Strip(key));
    const std::string_view rest = Strip(line.substr(at));
    if (rest.size() >= 2 && rest.front() == '"' && rest.back() == '"') {
        value = std::string(rest.substr(1, rest.size() - 2));
        return true;
    }
    take(at, '\0', value);
    value = std::string(Strip(value));
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        value = value.substr(1, value.size() - 2);
    }
    return true;
}

using IniValues = std::vector<std::pair<std::string, std::string>>;

/// The values of a section, in the file's order.
IniValues IniSection(const std::string& path, std::string_view section) {
    IniValues out;
    std::ifstream in(fs::path(path), std::ios::binary);
    bool inside = false;
    for (std::string line; std::getline(in, line);) {
        std::string_view t = Strip(line);
        if (t.starts_with("\xEF\xBB\xBF")) {
            t.remove_prefix(3);
        }
        if (!t.empty() && t[0] == '[') {
            const std::size_t end = t.find(']');
            inside = end != std::string_view::npos && Lower(t.substr(1, end - 1)) == section;
            continue;
        }
        std::string key, value;
        if (inside && IniLine(t, key, value)) {
            out.emplace_back(std::move(key), std::move(value));
        }
    }
    return out;
}

/// The game a pack is for, by the folder it is in: <textures>/.psxr-packs/<GAME>/<pack>, or <textures>/<GAME>.
std::string GameOf(const std::string& pack) {
    const fs::path p(pack);
    return p.parent_path().parent_path().filename() == ".psxr-packs" ? p.parent_path().filename().string()
                                                                     : p.filename().string();
}

bool ReadsIni(const std::string& pack) {
    std::error_code ec;
    return !fs::is_directory(fs::path(pack) / kFolder, ec) && fs::is_regular_file(fs::path(pack) / kIni, ec);
}

/// The values of a section of textures.ini, then those of the game's own ini, which [games] names.
IniValues PackIniSection(const std::string& pack, std::string_view section) {
    IniValues values = IniSection((fs::path(pack) / kIni).string(), section);
    const std::string game = Lower(GameOf(pack));
    for (const auto& [id, file] : IniSection((fs::path(pack) / kIni).string(), "games")) {
        if (Lower(id) == game && !file.empty() && file.find("..") == std::string::npos && Lower(file) != kIni) {
            const IniValues more = IniSection((fs::path(pack) / file).string(), section);
            values.insert(values.end(), more.begin(), more.end());
            break;
        }
    }
    return values;
}

struct IniTexture {
    std::string texture; ///< 24 hex digits
    std::string file;    ///< its path in the pack, as it is on disk
    uint64_t size = 0;
};

/// The textures of textures.ini that have a file, their base levels, and what the other levels add.
std::vector<IniTexture> IniTextures(const std::string& pack) {
    std::map<std::string, std::pair<std::string, uint64_t>> disk; // PPSSPP finds them whatever their case
    for (const P::File& f : P::ListFiles(pack)) {
        disk.emplace(Lower(f.path), std::make_pair(f.path, f.size));
    }
    const IniValues hashes = PackIniSection(pack, "hashes");
    std::vector<IniTexture> out;
    // Files in the pack's own folder named after their texture, which textures.ini needn't name
    for (auto& [name, file] : disk) {
        const std::string hash = name.substr(0, name.rfind('.'));
        const bool level = hash.size() > 25 && hash[24] == '_';
        if (name.find('/') == std::string::npos && (hash.size() == 24 || level) && AllHex(hash.substr(0, 24)) &&
            (name.ends_with(".png") || name.ends_with(".dds") || name.ends_with(".ktx2") || name.ends_with(".ktx") ||
             name.ends_with(".zim"))) {
            out.push_back({level && hash.substr(25) != "0" ? "" : hash.substr(0, 24), file.first,
                           std::exchange(file.second, 0)});
        }
    }
    const std::size_t named = out.size();
    for (const auto& [key, value] : hashes) {
        unsigned long long address = 0;
        unsigned hash = 0;
        int level = 0;
        if (value.empty() || value.find("..") != std::string::npos || value.find('|') != std::string::npos ||
            std::sscanf(key.c_str(), "%16llx%8x_%d", &address, &hash, &level) < 1) {
            continue;
        }
        std::string path = Lower(value);
        std::replace(path.begin(), path.end(), '\\', '/');
        while (path.starts_with("./")) {
            path.erase(0, 2);
        }
        auto it = disk.find(path);
        if (it == disk.end() && path.ends_with(".png")) { // an optimized copy, with the pack's own textures.ini
            it = disk.find(path.replace(path.size() - 4, 4, ".ktx"));
        }
        if (it == disk.end()) {
            continue;
        }
        char name[32];
        std::snprintf(name, sizeof(name), "%016llx%08x", address, hash);
        for (std::size_t i = 0; i < named; i++) { // textures.ini has the last word
            if (level == 0 && out[i].texture == name) {
                out[i].texture.clear();
            }
        }
        out.push_back({level == 0 ? name : "", it->second.first, std::exchange(it->second.second, 0)});
    }
    return out;
}

/// Each part's picture: its biggest PNG that isn't too big (Azahar's PickPreviews).
std::map<std::string, std::string> IniPreviews(const std::string& pack, const P::Layout& layout) {
    std::map<std::string, std::pair<uint64_t, std::string>> best;
    for (const IniTexture& t : IniTextures(pack)) {
        if (t.texture.empty() || t.size == 0 || t.size > kPreviewBytes || !Lower(t.file).ends_with(".png")) {
            continue;
        }
        for (std::size_t at = t.file.rfind('/'); at != std::string::npos && at > 0; at = t.file.rfind('/', at - 1)) {
            const std::string key = t.file.substr(0, at);
            if (layout.FindPart(key) != nullptr) {
                auto& b = best[key];
                if (t.size > b.first) {
                    b = {t.size, (fs::path(pack) / t.file).string()};
                }
                break;
            }
        }
    }
    std::map<std::string, std::string> out;
    for (auto& [key, b] : best) {
        out[key] = std::move(b.second);
    }
    return out;
}

std::string ListText(const std::string& folder, const P::Layout& layout, const P::State& state) {
    std::string out = std::string(PsxrTextureParts::kHeader) + "\n";
    for (const std::size_t i : P::Order(layout, state)) {
        const P::Group& g = layout.groups[i];
        for (const P::Part& p : g.parts) {
            out += (P::IsOn(layout, state, g, p) ? "+" : "-") + folder + p.key + "\n";
        }
    }
    return out;
}

} // namespace

bool OfferedFor(const std::string& console) {
    return console == "PS2" || console == "PS1" || console == "PSP";
}

std::string CoreFolder(const std::string& pack) {
    return ReadsIni(pack) ? std::string{} : std::string(kFolder) + "/";
}

std::vector<P::File> Files(const std::string& pack) {
    if (!ReadsIni(pack)) {
        const std::string dir = (fs::path(pack) / kFolder).string();
        std::error_code ec;
        return fs::is_directory(dir, ec) ? P::ListFiles(dir) : std::vector<P::File>{};
    }
    std::vector<P::File> out;
    std::set<std::string> seen;
    for (const IniTexture& t : IniTextures(pack)) {
        const std::size_t slash = t.file.rfind('/');
        const std::string name = (slash == std::string::npos ? "" : t.file.substr(0, slash + 1)) + kIniTexture +
                                 t.texture + ".png";
        if (!t.texture.empty() && seen.insert(name).second) {
            out.push_back({name, t.size});
        }
    }
    return out;
}

bool HasIndexed(const std::string& pack) {
    const IniValues indexed = PackIniSection(pack, "indexed");
    return std::any_of(indexed.begin(), indexed.end(),
                       [](const auto& v) { return Lower(v.second) != "false" && v.second != "0"; });
}

P::Layout Build(const std::vector<P::File>& files, const P::Hints& hints) {
    UseNames();
    return P::Build(files, hints);
}

bool IsTexture(std::string_view file_name) {
    const std::string stem = Stem(file_name);
    if (stem.empty()) {
        return false;
    }
    if (stem.rfind(kIniTexture, 0) == 0) { // PPSSPP: Files()' names
        return stem.size() == 4 + 24 && AllHex(std::string_view(stem).substr(4));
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
    const bool ini = ReadsIni(pack);
    if (!ini && !fs::is_directory(dir, ec)) {
        return r;
    }
    r.state = P::ReadState(pack);
    r.layout = previews && !ini ? P::Scan(dir, r.state.hints) : P::Build(Files(pack), r.state.hints);
    if (!previews) {
        return r;
    }
    std::map<std::string, std::string> ini_previews;
    // An optimized copy has KTX files: the pictures come from the pack it was made from
    if (ini && !original.empty()) {
        ini_previews = IniPreviews(original, r.layout);
    }
    if (ini) {
        ini_previews.merge(IniPreviews(pack, r.layout));
    }
    P::Layout from;
    const std::string from_dir = original.empty() ? "" : (fs::path(original) / kFolder).string();
    if (!from_dir.empty() && fs::is_directory(from_dir, ec)) {
        from = P::Scan(from_dir, r.state.hints);
    }
    for (const P::Group& g : r.layout.groups) {
        for (const P::Part& p : g.parts) {
            std::string path = p.preview;
            if (const auto it = ini_previews.find(p.key); it != ini_previews.end()) {
                path = it->second;
            }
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
    const std::string text = ListText(CoreFolder(pack), layout, state);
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
