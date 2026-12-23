// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/pack_layers.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <system_error>

#include "common/atomic_file.h"
#include "core/custom_tex/download.h"
#include "pcsx2/GS/Renderers/HW/PsxrTextureParts.h"
#include "vr/log.h"
#include "vr/mods/pack_parts.h"

namespace fs = std::filesystem;

namespace {

namespace Tex = PSXR::VR::Mods::Tex;
namespace PackParts = PSXR::VR::Mods::PackParts;
namespace P = CustomTex::Parts;
namespace L = CustomTex::Layers;

std::mutex g_mutex; ///< the service's thread, and a game's start (the crash guard)
Tex::Catalog g_catalog;
std::map<std::string, L::PackData> g_read; ///< the packs' files, by folder

Tex::Place PlaceOf(const std::string& load_dir) {
    const fs::path load(load_dir);
    Tex::Place p;
    p.textures_root = load.parent_path().string();
    p.folder = load.filename().string();
    return p;
}

std::string StatePath(const std::string& load_dir, u64) {
    return (fs::path(PlaceOf(load_dir).Library()) / L::kStateFile).string();
}

/// The files are listed once; the choices are read each time, as a page may have changed them.
L::PackData ReadPack(const std::string& pack, const std::atomic_bool*) {
    std::lock_guard lock{g_mutex};
    P::State state = P::ReadState(pack);
    auto it = g_read.find(pack);
    if (it == g_read.end()) {
        L::PackData d;
        d.pack = pack;
        d.files = PackParts::Files(pack);
        d.layout = PackParts::Build(d.files, state.hints);
        it = g_read.emplace(pack, std::move(d)).first;
    } else if (!(it->second.state.hints == state.hints)) {
        it->second.layout = PackParts::Build(it->second.files, state.hints);
    }
    it->second.state = std::move(state);
    return it->second;
}

void UseHost() {
    static const bool once = [] {
        L::HostPacks host;
        host.state_path = StatePath;
        host.read = ReadPack;
        L::SetHostPacks(host);
        return true;
    }();
    (void)once;
}

CustomTex::Paths PathsOf(const Tex::Place& place) {
    UseHost();
    return {place.Load()};
}

std::string ReadText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/// PsxrTextureParts.h's list of packs; "" with fewer than two on.
std::string CoreText(const Tex::Place& place, const L::Game& game) {
    const std::vector<std::string> packs = L::Packs(game.list);
    if (packs.size() < 2) {
        return {};
    }
    std::error_code ec;
    const std::string library = fs::weakly_canonical(place.Library(), ec).generic_string();
    std::string out = std::string(PsxrTextureParts::kPacksHeader) + "\n";
    std::map<std::string, std::size_t> number, last;
    for (const std::string& pack : packs) {
        const std::size_t n = number.size();
        number.emplace(pack, n);
        const fs::path p(pack);
        out += "=" + (p.parent_path().generic_string() == library ? p.filename().string() : pack) + "\n";
    }
    for (std::size_t n = 0; n < game.list.entries.size(); n++) {
        last[game.list.entries[n].pack] = n;
    }
    for (std::size_t n = 0; n < game.list.entries.size(); n++) {
        const L::Entry& e = game.list.entries[n];
        const std::string at = std::to_string(number[e.pack]) + " ";
        if (const auto d = game.data.find(e.pack); d != game.data.end()) {
            const P::Layout& layout = d->second.layout;
            const std::string folder = PackParts::CoreFolder(e.pack);
            for (const std::size_t i : P::Order(layout, d->second.state)) {
                const P::Group& g = layout.groups[i];
                if (!e.key.empty() && g.key != e.key) {
                    continue;
                }
                for (const P::Part& p : g.parts) {
                    out += (P::IsOn(layout, d->second.state, g, p) ? "+" : "-") + at + folder + p.key + "\n";
                }
            }
        }
        if (last[e.pack] == n) {
            out += "+" + at + "\n"; // its files outside every part
        }
    }
    return out;
}

} // namespace

// ---- What layers.cpp reads of the host ----

namespace CustomTex {

std::vector<Pack> ListPacks(const Paths& paths, u64) {
    Tex::Catalog catalog;
    {
        std::lock_guard lock{g_mutex};
        catalog = g_catalog;
    }
    std::vector<Pack> out;
    for (const Tex::Pack& p : Tex::ListPacks(PlaceOf(paths.load_dir), catalog)) {
        out.push_back({p.id, p.name, p.path, p.active});
    }
    return out;
}

Result Activate(const Paths& paths, u64, const Pack& pack) {
    Tex::Pack p;
    p.path = pack.path;
    const Tex::Result r = Tex::Activate(PlaceOf(paths.load_dir), p);
    return {r.ok, r.error, r.moved};
}

Result Deactivate(const Paths& paths, u64) {
    const Tex::Result r = Tex::Deactivate(PlaceOf(paths.load_dir));
    return {r.ok, r.error, r.moved};
}

std::optional<std::string> Download::MarkerId(const std::string& pack) {
    const auto marker = Tex::ReadMarker(pack);
    return marker && !marker->id.empty() ? std::optional(marker->id) : std::nullopt;
}

} // namespace CustomTex

namespace PSXR::VR::Mods::PackLayers {

void SetCatalog(const Tex::Catalog& catalog) {
    std::lock_guard lock{g_mutex};
    g_catalog = catalog;
}

void Forget() {
    std::lock_guard lock{g_mutex};
    g_read.clear();
}

std::vector<Tex::Pack> ListPacks(const Tex::Place& place, const Tex::Catalog& catalog) {
    std::vector<Tex::Pack> packs = Tex::ListPacks(place, catalog);
    const L::State on = L::Current(PathsOf(place), 0);
    for (Tex::Pack& p : packs) {
        p.active = L::Has(on, p.id);
    }
    return packs;
}

L::Game Load(const Tex::Place& place) {
    return L::Game::Load(PathsOf(place), 0);
}

void SyncCore(const Tex::Place& place, const L::Game& game) {
    const fs::path path = fs::path(place.Library()) / PsxrTextureParts::kPacksFile;
    const std::string text = CoreText(place, game);
    std::error_code ec;
    if (text.empty()) {
        fs::remove(path, ec);
        return;
    }
    if (fs::exists(path, ec) && ReadText(path) == text) {
        return;
    }
    if (!Common::WriteFileAtomic(path.string(), text)) {
        VR_LOG_WARNING("mods: texture packs: cannot write %s", path.string().c_str());
    }
}

Tex::Result Save(const Tex::Place& place, L::Game& game) {
    const std::set<std::string> changed = game.dirty;
    const CustomTex::Result r = game.Save(PathsOf(place), 0);
    for (const std::string& pack : changed) {
        if (const auto d = game.data.find(pack); d != game.data.end()) {
            PackParts::SyncList(pack, d->second.layout, d->second.state);
        }
    }
    game = Load(place); // as it is on disk now (a real folder may have moved into the library)
    SyncCore(place, game);
    return {r.ok, r.error, r.backed_up};
}

Tex::Result TurnOff(const Tex::Place& place, const std::string& pack) {
    const CustomTex::Result r = L::TurnOff(PathsOf(place), 0, pack);
    SyncCore(place, Load(place));
    return {r.ok, r.error, r.backed_up};
}

} // namespace PSXR::VR::Mods::PackLayers
