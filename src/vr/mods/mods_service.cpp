// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/mods_service.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include "common/folder_link.h"
#include "frame_xr/menu/cheat_entry.h"
#include "frame_xr/menu/mods_tab.h"
#include "vr/framegen/dll_files.h"
#include "vr/post/shader_files.h"
#include "vr/libretro/libretro_frontend.h"
#include "vr/log.h"
#include "vr/mods/archive.h"
#include "vr/mods/chd_disc.h"
#include "vr/mods/crash_watch.h"
#include "vr/mods/cheat_codes.h"
#include "vr/mods/cheat_db.h"
#include "vr/mods/disc_patch.h"
#include "vr/mods/http.h"
#include "vr/mods/mods_bus.h"
#include "vr/mods/mods_util.h"
#include "vr/mods/preload_budget.h"
#include "vr/platform.h"
#include "pcsx2/GS/Renderers/HW/PsxrTextureParts.h"
#include "vr/mods/textures.h"
#ifdef PSXR_OPTIMIZE_PACKS // PSXR next-optimize: Optimize for Frame (not on Android)
#include "core/custom_tex/convert.h"
#include "core/custom_tex/optimize.h"
#include "vr/mods/optimize_packs.h"
#include "vr/mods/pack_layers.h"
#include "vr/mods/pack_parts.h"
#endif

namespace PSXR::VR::Mods {

namespace fs = std::filesystem;
namespace Menu = FrameXr::Menu;
#ifdef PSXR_OPTIMIZE_PACKS
namespace P = CustomTex::Parts;
#endif

namespace {

// ---- Where things come from ----------------------------------------------------------------

/// The catalogue's branch the app reads (the owner's repo; AGENTS.md "publishing").
constexpr const char* kCatalogRef = "main";
constexpr const char* kLibretroPrefix = "https://raw.githubusercontent.com/libretro/libretro-database/";

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

/// A file of the catalogue or libretro-database read from a folder (tests: no download), or "".
std::string LocalFor(const std::string& url) {
    const std::string fixes =
        "https://raw.githubusercontent.com/" + std::string(Catalog::kRepo) + "/";
    if (url.rfind(fixes, 0) == 0) {
        const std::string dir = Env("PSXR_MODS_CATALOG");
        const std::size_t slash = url.find('/', fixes.size()); // after the ref
        if (!dir.empty() && slash != std::string::npos) {
            return dir + url.substr(slash);
        }
    }
    if (url.rfind(kLibretroPrefix, 0) == 0) {
        const std::string dir = Env("PSXR_MODS_LIBRETRO_DB");
        const std::size_t slash = url.find('/', std::string(kLibretroPrefix).size());
        if (!dir.empty() && slash != std::string::npos) {
            std::string rest = url.substr(slash);
            // "%20" and the like: the files' own names
            std::string plain;
            for (std::size_t i = 0; i < rest.size(); i++) {
                if (rest[i] == '%' && i + 2 < rest.size()) {
                    plain += static_cast<char>(std::stoi(rest.substr(i + 1, 2), nullptr, 16));
                    i += 2;
                } else {
                    plain += rest[i];
                }
            }
            return dir + plain;
        }
    }
    return {};
}

CheatDb::Fetched Fetch(const std::string& url, std::size_t max_bytes) {
    CheatDb::Fetched out;
    if (const std::string local = LocalFor(url); !local.empty()) {
        const auto data = ReadFile(local, max_bytes + 1);
        if (!data) {
            out.status = 404;
            out.error = "Not Found";
        } else if (data->size() > max_bytes) {
            out.error = "Reply too large";
        } else {
            out.status = 200;
            out.body = *data;
        }
        VR_LOG_INFO("mods: %s from %s (%s)", url.c_str(), local.c_str(),
                    out.status == 200 ? "read" : "missing");
        return out;
    }
    Http::Request r;
    r.url = url;
    r.max_bytes = max_bytes;
    const Http::Reply reply = Http::Get(r);
    out.status = reply.status;
    out.body = reply.body;
    out.error = reply.error;
    if (out.error.empty() && reply.status != 200) {
        out.error = reply.status == 404 ? "Not Found" : "HTTP " + std::to_string(reply.status);
    }
    VR_LOG_INFO("mods: GET %s: %d %s", url.c_str(), reply.status, out.error.c_str());
    return out;
}

// ---- A game's state (games/<key>.json) -------------------------------------------------------

struct Installed {
    bool active = true;
    std::string patch;   ///< disc_patch: the downloaded patch file
    bool applied = false; ///< disc_patch: the image is patched
    std::string pending; ///< disc_patch: "apply", "remove", "delete" at the next start
    std::string failed;  ///< disc_patch: why the last try failed
};

struct GameState {
    std::vector<CheatDb::Cheat> downloaded;
    std::set<std::string> cheats_on; ///< "c:<catalogue id>", "d:<name>"
    std::map<std::string, Installed> mods;
    int custom_textures = -1;
    int preload = -1; ///< PSXR next-files: Azahar's Preload (-1 never set: off)
};

std::string StatePath(const std::string& data_dir, const std::string& key) {
    std::string name;
    for (const char c : key) {
        name += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' ||
                 c == ' ' || c == '(' || c == ')')
                    ? c
                    : '_';
    }
    return data_dir + "/games/" + name + ".json";
}

GameState LoadState(const std::string& path) {
    GameState s;
    const auto text = ReadFile(path, 8u << 20);
    if (!text) {
        return s;
    }
    rapidjson::Document d;
    if (d.Parse(text->data(), text->size()).HasParseError() || !d.IsObject()) {
        VR_LOG_WARNING("mods: %s is no JSON: started again", path.c_str());
        return s;
    }
    const auto str = [](const rapidjson::Value& o, const char* k) {
        return o.HasMember(k) && o[k].IsString() ? std::string(o[k].GetString()) : std::string();
    };
    if (d.HasMember("downloaded") && d["downloaded"].IsArray()) {
        for (const auto& c : d["downloaded"].GetArray()) {
            if (c.IsObject()) {
                s.downloaded.push_back({str(c, "name"), str(c, "code"), str(c, "category")});
            }
        }
    }
    if (d.HasMember("cheats_on") && d["cheats_on"].IsArray()) {
        for (const auto& c : d["cheats_on"].GetArray()) {
            if (c.IsString()) {
                s.cheats_on.insert(c.GetString());
            }
        }
    }
    if (d.HasMember("mods") && d["mods"].IsObject()) {
        for (const auto& m : d["mods"].GetObject()) {
            if (!m.value.IsObject()) {
                continue;
            }
            Installed i;
            i.active = !m.value.HasMember("active") || !m.value["active"].IsBool() ||
                       m.value["active"].GetBool();
            i.patch = str(m.value, "patch");
            i.applied = m.value.HasMember("applied") && m.value["applied"].IsBool() &&
                        m.value["applied"].GetBool();
            i.pending = str(m.value, "pending");
            i.failed = str(m.value, "failed");
            s.mods[m.name.GetString()] = i;
        }
    }
    if (d.HasMember("custom_textures") && d["custom_textures"].IsInt()) {
        s.custom_textures = d["custom_textures"].GetInt();
    }
    if (d.HasMember("preload") && d["preload"].IsInt()) {
        s.preload = d["preload"].GetInt();
    }
    return s;
}

bool SaveState(const std::string& path, const GameState& s) {
    rapidjson::StringBuffer buf;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> w(buf);
    w.StartObject();
    w.Key("downloaded");
    w.StartArray();
    for (const auto& c : s.downloaded) {
        w.StartObject();
        w.Key("name");
        w.String(c.name.c_str());
        w.Key("code");
        w.String(c.code.c_str());
        w.Key("category");
        w.String(c.category.c_str());
        w.EndObject();
    }
    w.EndArray();
    w.Key("cheats_on");
    w.StartArray();
    for (const auto& c : s.cheats_on) {
        w.String(c.c_str());
    }
    w.EndArray();
    w.Key("mods");
    w.StartObject();
    for (const auto& [id, i] : s.mods) {
        w.Key(id.c_str());
        w.StartObject();
        w.Key("active");
        w.Bool(i.active);
        if (!i.patch.empty()) {
            w.Key("patch");
            w.String(i.patch.c_str());
            w.Key("applied");
            w.Bool(i.applied);
        }
        if (!i.pending.empty()) {
            w.Key("pending");
            w.String(i.pending.c_str());
        }
        if (!i.failed.empty()) {
            w.Key("failed");
            w.String(i.failed.c_str());
        }
        w.EndObject();
    }
    w.EndObject();
    w.Key("custom_textures");
    w.Int(s.custom_textures);
    w.Key("preload");
    w.Int(s.preload);
    w.EndObject();
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    return WriteFileAtomic(path, std::string_view(buf.GetString(), buf.GetSize()));
}

// ---- Helpers ---------------------------------------------------------------------------------

std::string ConsoleTag(const std::string& console) { // "ps1", as the catalogue writes it
    return Lower(console);
}

std::string EmulatorOf(const std::string& console) {
    return console == "PS2" ? "pcsx2" : console == "PSP" ? "ppsspp" : "duckstation";
}

/// "SLUS-21207" when the key is a serial (letters, a dash, digits), else "".
std::string SerialOf(const std::string& key) {
    const std::size_t dash = key.find('-');
    if (dash < 3 || dash > 5 || dash + 3 > key.size()) {
        return {};
    }
    for (std::size_t i = 0; i < key.size(); i++) {
        const unsigned char c = static_cast<unsigned char>(key[i]);
        if (i < dash ? !std::isupper(c) : i > dash && !std::isdigit(c)) {
            return {};
        }
    }
    return key;
}

/// The name without its bracketed parts, squashed (cheat_db's BareName, for the catalogue).
std::string Bare(std::string_view s) {
    std::string out;
    int depth = 0;
    for (const char c : s) {
        if (c == '(' || c == '[') {
            depth++;
        } else if ((c == ')' || c == ']') && depth > 0) {
            depth--;
        } else if (depth == 0 && std::isalnum(static_cast<unsigned char>(c))) {
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    return out;
}

bool CodeKindFits(Catalog::Kind kind, const std::string& console) {
    switch (kind) {
    case Catalog::Kind::Pnach: return console == "PS2";
    case Catalog::Kind::Gameshark: return console == "PS1";
    case Catalog::Kind::Cwcheat: return console == "PSP";
    default: return false;
    }
}

std::string JoinLines(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& l : lines) {
        if (!out.empty()) {
            out += '\n';
        }
        out += l;
    }
    return out;
}

/// "https://github.com/..." links aren't opened by PSXR (no browser on the menu yet): no link.
std::string NoLink(const std::string&) {
    return {};
}

// ---- PSXR next-files: Install from Zip's browser (Azahar's frame_mods.cpp) -----------------

std::string HomeDir() {
    const std::string home = Platform::HomeFolder();
    return home.empty() ? home : fs::path(home).lexically_normal().string();
}

/// "~/Downloads/Packs" for a folder under the home folder.
std::string FolderText(const std::string& folder) {
    const std::string home = HomeDir();
    if (!home.empty() && folder == home) {
        return "~";
    }
    if (!home.empty() && folder.rfind(home + static_cast<char>(fs::path::preferred_separator), 0) == 0) {
        return "~" + folder.substr(home.size());
    }
    return folder;
}

bool IsDirPath(const std::string& p) {
    std::error_code ec;
    return !p.empty() && fs::is_directory(p, ec);
}

/// Downloads, Documents, Home where they are (Qt's standard places in Azahar).
std::vector<Menu::ZipChip> QuickFolders() {
    std::vector<Menu::ZipChip> chips;
#if defined(__ANDROID__)
    const std::string home;
    const std::string downloads = "/sdcard/Download", documents = "/sdcard/Documents";
#else
    const std::string home = HomeDir();
    const std::string downloads = home.empty() ? "" : home + "/Downloads";
    const std::string documents = home.empty() ? "" : home + "/Documents";
#endif
    for (const auto& [label, path] : {std::pair<const char*, std::string>{"Downloads", downloads},
                                      {"Documents", documents},
                                      {"Home", home}}) {
        if (IsDirPath(path)) {
            chips.push_back({label, path});
        }
    }
    return chips;
}

bool EndsWithNoCase(const std::string& name, std::string_view e) {
    std::string l = name;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return std::tolower(c); });
    return l.size() > e.size() && l.compare(l.size() - e.size(), e.size(), e) == 0;
}

bool IsArchiveName(const std::string& name) {
    return EndsWithNoCase(name, ".zip") || EndsWithNoCase(name, ".7z");
}

/// PSXR: a cheat file in the consoles' forms (Azahar's .txt; libretro's .cht; PCSX2's .pnach).
bool IsCheatFileName(const std::string& name) {
    return EndsWithNoCase(name, ".txt") || EndsWithNoCase(name, ".cht") || EndsWithNoCase(name, ".pnach");
}

bool IsShaderFileName(const std::string& name) {
    return EndsWithNoCase(name, ".slang") || EndsWithNoCase(name, ".slangp");
}

bool IsDllFileName(const std::string& name) {
    return EndsWithNoCase(name, ".dll");
}

/// Lossless Scaling's folder where there is one: of the places Frame Generation looks for the DLL
/// (dll_files.h: Steam's libraries, PSXR_LSFG_DLL's), the first one named so.
std::string LosslessScalingFolder() {
    for (const std::string& dll : FrameGen::CandidatePaths()) {
        const fs::path folder = fs::path(dll).parent_path();
        if (folder.filename() == "Lossless Scaling" && IsDirPath(folder.string())) {
            return folder.lexically_normal().string();
        }
    }
    return {};
}

struct Listing {
    bool ok = false;
    std::vector<Menu::ZipEntry> entries;
};

/// The folder's subfolders and the files the target takes (hidden ones left out), folders first,
/// by name, at most 1000.
Listing ListFolder(const std::string& folder, Menu::ZipTarget target) {
    constexpr std::size_t kMax = 1000;
    Listing out;
    std::error_code ec;
    fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        return out;
    }
    out.ok = true;
    std::vector<Menu::ZipEntry> folders, files;
    for (fs::directory_iterator end; !ec && it != end && folders.size() + files.size() < kMax;
         it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.empty() || name[0] == '.') {
            continue;
        }
        std::error_code e2;
        const bool takes =
            target == Menu::ZipTarget::LosslessDll ? IsDllFileName(name)
            : target == Menu::ZipTarget::Shaders   ? IsShaderFileName(name)
            : target == Menu::ZipTarget::Cheats    ? IsArchiveName(name) || IsCheatFileName(name)
                                                   : IsArchiveName(name);
        if (it->is_directory(e2)) {
            folders.push_back({name, true, {}});
        } else if (it->is_regular_file(e2) && takes) {
            const auto size = it->file_size(e2);
            files.push_back({name, false, e2 ? std::string{} : Tex::SizeText(size)});
        }
    }
    const auto by_name = [](const Menu::ZipEntry& a, const Menu::ZipEntry& b) {
        const auto lower = [](std::string t) {
            std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return std::tolower(c); });
            return t;
        };
        return lower(a.name) < lower(b.name);
    };
    std::sort(folders.begin(), folders.end(), by_name);
    std::sort(files.begin(), files.end(), by_name);
    out.entries = std::move(folders);
    out.entries.insert(out.entries.end(), files.begin(), files.end());
    return out;
}

/// Azahar's Zip::ShortError: an archive error in a few words for the page.
std::string ShortError(const std::string& e) {
    const auto has = [&](std::string_view needle) { return e.find(needle) != std::string::npos; };
    if (has("not a zip, 7z or rar")) {
        return "Not a Zip or 7z File";
    }
    if (has("free space") || has("Not enough")) {
        return "Not Enough Space";
    }
    if (has("unsafe") || has("links or special")) {
        return "Unsafe Archive";
    }
    if (has("too large")) {
        return "Too Large";
    }
    if (has("Cannot read")) {
        return "Can't Read the File";
    }
    if (has("not supported") || has("Unsupported")) {
        return "Unsupported Archive";
    }
    if (has("No textures")) {
        return "No Textures Found";
    }
    return "Bad Archive";
}

// ---- The service ---------------------------------------------------------------------------

class Service {
public:
    void Configure(const Config& c) {
        std::unique_lock lock{mutex};
        config = c;
        crash.SetDir(c.data_dir.empty() ? std::string() : c.data_dir + "/crash-guard/");
        if (!thread.joinable()) {
            thread = std::thread([this] { Run(); });
            thread.detach();
            TheBus().SetWaker([](void* self) { static_cast<Service*>(self)->Wake(); }, this);
        }
    }

    void SetGame(const Game& g) {
        {
            std::unique_lock lock{mutex};
            if (g == game) {
                return;
            }
            // PCSX2 names a game again once its ELF is in (the CRC, the title): the same run
            const bool same_run = !g.key.empty() && g.key == game.key && g.console == game.console;
            if (!same_run) {
                crash.Stopped();
                turned_off.clear();
            }
            game = g;
            game_serial++;
            if (!g.console.empty()) {
                VR_LOG_INFO("mods: game %s \"%s\" (%s, serial %s, crc %s)", g.key.c_str(),
                            g.title.c_str(), g.console.c_str(),
                            SerialOf(g.key).empty() ? "none" : SerialOf(g.key).c_str(),
                            g.crc.empty() ? "none" : g.crc.c_str());
            } else {
                VR_LOG_INFO("mods: no game");
            }
            if (!config.data_dir.empty() && !g.console.empty()) {
                if (!same_run) {
                    TurnOffCrashed(g); // a disc patch among them is taken out just below
                }
                ApplyPendingPatches(g); // before the core opens the image
                if (!same_run) {
                    crash.Started(g.console, g.key, ActiveAtStart(g), !turned_off.empty());
                }
            }
        }
        Wake();
    }

    Game Current() {
        std::unique_lock lock{mutex};
        return game;
    }

    void Wake() {
        std::unique_lock lock{mutex};
        woken = true;
        cv.notify_all();
    }

    /// PSXR next-memory: see TexturesOffForMemory (mods_service.h).
    void TexturesOffForMemory() {
        if (!textures_off_for_memory.exchange(true)) {
            VR_LOG_INFO("mods: custom textures off for this game (memory)");
        }
        textures_off_new = true;
        Wake(); // the thread publishes it (the cores turn their texture replacement off)
    }

    Wanted GetWanted() {
        std::unique_lock lock{wanted_mutex};
        return wanted;
    }
    uint64_t Generation() const { return wanted_generation.load(); }

    void SetPs2Sink(std::function<void(const Wanted&)> sink) {
        std::unique_lock lock{wanted_mutex};
        ps2_sink = std::move(sink);
    }

    void GameFailed() { crash.Failed(); }
    void GameFrame() { crash.Frame(); }
    void SetTurnedOffHook(std::function<void(const std::string&)> hook) {
        std::unique_lock lock{mutex};
        turned_off_hook = std::move(hook);
    }

    /// The running game was reset (the core's thread).
    void Restarted() {
        restarted = true;
        Wake();
    }

private:
    // ---- The thread ----
    void Run() {
        auto ticked = std::chrono::steady_clock::now();
        for (;;) {
            Game g;
            uint64_t serial = 0;
            {
                std::unique_lock lock{mutex};
                cv.wait_for(lock, std::chrono::milliseconds(Polling() ? 250 : crash.Watching() ? 1000 : 2000),
                            [this] { return woken; });
                woken = false;
                g = game;
                serial = game_serial;
            }
            if (serial != seen_serial) {
                seen_serial = serial;
                StartGame(g);
            }
            const auto now = std::chrono::steady_clock::now();
            if (crash.Tick(std::chrono::duration<double>(now - ticked).count())) {
                NoticeTurnedOff();
            }
            ticked = now;
            if (restarted.exchange(false)) {
                crash.Restarted(ActiveNow());
                verdict_key.clear(); // Preload: the room is looked at again for the new start
                if (tex_needs_restart) {
                    VR_LOG_INFO("mods: the game started again: the texture change is in");
                    tex_needs_restart = false; // Azahar's snackbar goes with the next start
                }
            }
            for (Request& r : TheBus().Take()) {
                Handle(r);
            }
            if (textures_off_new.exchange(false) && !cur.console.empty()) {
                PublishWanted(); // PSXR next-memory: TexturesOffForMemory
            }
            Poll();
            Publish();
        }
    }

    bool Polling() const {
        return tex_downloading || installing.load() || cheats_state == Menu::DownloadState::Downloading ||
               lossless_importing || OptimizeBusy();
    }

    // ---- The crash guard (Azahar's frame_crash_guard.cpp; crash_watch.h) ----
    using CrashItem = CrashWatch::Item;

    /// SetGame's, under `mutex`, before the core opens the game: what the last run left marked is
    /// turned off, never deleted.
    void TurnOffCrashed(const Game& g) {
        const std::vector<CrashItem> crashed = crash.Crashed(g.console, g.key);
        if (crashed.empty()) {
            return;
        }
        const std::string file = StatePath(config.data_dir, g.key);
        GameState s = LoadState(file);
        for (const CrashItem& item : crashed) {
            bool off = false;
            if (item.kind == CrashItem::Kind::Mod) {
                const auto it = s.mods.find(item.id);
                if (it != s.mods.end() && it->second.active) {
                    it->second.active = false;
                    if (!it->second.patch.empty()) {
                        it->second.pending = it->second.applied ? "remove" : "";
                    }
                    off = true;
                }
            } else if (const auto place = PlaceFor(g, DiscSerial(g))) {
                for (const Tex::Pack& p : PacksAt(*place, {})) {
                    if (p.active && p.id == item.id) {
                        const Tex::Result r = SetPackOn(*place, p, false); // the others stay on
                        off = r.ok;
                        if (!r.ok) {
                            VR_LOG_WARNING("mods: crash guard: pack %s not turned off: %s",
                                           item.name.c_str(), r.error.c_str());
                        }
                    }
                }
                pack_turned_off = pack_turned_off || off;
            }
            if (off) {
                VR_LOG_INFO("mods: crash guard: the last run of %s closed unexpectedly: %s %s turned off",
                            g.key.c_str(), item.kind == CrashItem::Kind::Mod ? "mod" : "pack",
                            item.id.c_str());
                turned_off.push_back(item);
            }
        }
        if (!turned_off.empty()) {
            SaveState(file, s);
            turned_off_serial++;
        }
    }

    static std::vector<CrashItem> ActiveMods(const GameState& s) {
        std::vector<CrashItem> items;
        for (const auto& [id, i] : s.mods) {
            if (i.active && (i.patch.empty() || i.applied)) {
                items.push_back({CrashItem::Kind::Mod, id, {}});
            }
        }
        return items;
    }

    /// SetGame's, under `mutex`: what is on as the game starts (the packs' folders are read only
    /// when one of them is new).
    std::vector<CrashItem> ActiveAtStart(const Game& g) const {
        std::vector<CrashItem> items = ActiveMods(LoadState(StatePath(config.data_dir, g.key)));
        if (crash.HasNew(g.console, g.key, CrashItem::Kind::Pack)) {
            if (const auto place = PlaceFor(g, DiscSerial(g))) {
                for (const Tex::Pack& p : PacksAt(*place, {})) {
                    if (p.active) {
                        items.push_back({CrashItem::Kind::Pack, p.id, p.name});
                    }
                }
            }
        }
        return items;
    }

    /// The thread's: the same for the running game.
    std::vector<CrashItem> ActiveNow() const {
        std::vector<CrashItem> items = ActiveMods(state);
        for (const Tex::Pack& p : packs) {
            if (p.active) {
                items.push_back({CrashItem::Kind::Pack, p.id, p.name});
            }
        }
        return items;
    }

    /// The packs on changed from `before`'s: those off now are no longer new, those on now are.
    void NotePacks(const std::vector<Tex::Pack>& before) {
        const auto was_on = [](const std::vector<Tex::Pack>& list, const std::string& id) {
            return std::any_of(list.begin(), list.end(),
                               [&id](const Tex::Pack& p) { return p.active && p.id == id; });
        };
        for (const Tex::Pack& p : before) {
            if (p.active && !was_on(packs, p.id)) {
                crash.TurnedOff(cur.console, cur.key, CrashItem::Kind::Pack, p.id);
            }
        }
        for (const Tex::Pack& p : packs) {
            if (p.active && !was_on(before, p.id)) { // PCSX2 has it at once, the other cores at their next start
                crash.TurnedOn(cur.console, cur.key, {CrashItem::Kind::Pack, p.id, p.name},
                               cur.console == "PS2");
            }
        }
    }

    /// The packs of a place, `active` on every one that is on.
    static std::vector<Tex::Pack> PacksAt(const Tex::Place& place, const Tex::Catalog& catalog) {
#ifdef PSXR_OPTIMIZE_PACKS
        return PackLayers::ListPacks(place, catalog);
#else
        return Tex::ListPacks(place, catalog);
#endif
    }

    /// One pack on or off. The others stay as they are where several can be on (pack_layers.h); a pair's
    /// copies take each other's place.
    static Tex::Result SetPackOn(const Tex::Place& place, const Tex::Pack& p, bool on) {
#ifdef PSXR_OPTIMIZE_PACKS
        if (!on) {
            return PackLayers::TurnOff(place, p.id);
        }
        PackLayers::L::Game g = PackLayers::Load(place);
        if (g.Find(p.id) == nullptr) {
            return {false, "The texture pack folder is missing: " + p.path};
        }
        g.SetOn(p.id, true);
        return PackLayers::Save(place, g);
#else
        return on ? Tex::Activate(place, p) : Tex::Deactivate(place);
#endif
    }

    /// The files of the packs that are on changed, or their order: PCSX2 looks every texture up again at
    /// once (PsxrModsSink), the other cores read them as the game starts.
    void PacksTouched() {
        tex_needs_restart = cur.console != "PS2";
        packs_changed++;
        PublishWanted();
    }

    void NoticeTurnedOff() {
        std::vector<std::string> names;
        std::function<void(const std::string&)> hook;
        {
            std::unique_lock lock{mutex};
            names = NamesOf(turned_off);
            hook = turned_off_hook;
        }
        if (names.empty()) {
            return;
        }
        const std::string text = ::Mods::CrashGuard::TurnedOffText(names);
        VR_LOG_INFO("mods: crash guard: %s", text.c_str());
        if (hook) {
            hook(text);
        } else {
            TheBus().AskOpenMenu();
        }
    }

    static std::vector<std::string> NamesOf(const std::vector<CrashItem>& items) {
        std::vector<std::string> names;
        for (const CrashItem& i : items) {
            names.push_back(i.name.empty() ? i.id : i.name);
        }
        return names;
    }

    /// The notice's Turn Back On (each is new again: watched), or the notice dismissed.
    void TurnBackOn(bool on) {
        std::vector<CrashItem> items;
        {
            std::unique_lock lock{mutex};
            if (game.key != cur.key || game.console != cur.console) {
                return; // another game started meanwhile: its own notice
            }
            items = std::exchange(turned_off, {});
        }
        if (!on || items.empty()) {
            return;
        }
        bool ok = true;
        for (const CrashItem& item : items) {
            bool back = false;
            if (item.kind == CrashItem::Kind::Mod) {
                SetModActive(item.id, true);
                const auto it = state.mods.find(item.id);
                back = it != state.mods.end() && it->second.active;
            } else {
                SelectPack(item.id, true);
                back = std::any_of(packs.begin(), packs.end(), [&](const Tex::Pack& p) {
                    return p.active && p.id == item.id;
                });
            }
            VR_LOG_INFO("mods: crash guard: %s %sturned back on", item.id.c_str(), back ? "" : "not ");
            ok = ok && back;
        }
        if (!ok) {
            TheBus().Toast("Not Turned Back On");
        }
    }

    void StartGame(const Game& g) {
        if (textures_off_for_memory.exchange(false)) { // PSXR next-memory: back for the next game
            VR_LOG_INFO("memwarn: custom textures back on for the next game");
        }
        cur = g;
        cur_serial = DiscSerial(g);
        if (pack_turned_off.exchange(false)) {
            packs_changed++; // PCSX2 may have read the pack already
        }
        state = {};
        state_path.clear();
        cheats_state = Menu::DownloadState::Idle;
        cheats_status.clear();
        mods_dialog = {};
        tex_dialog = {};
        pending_pack.clear();
        pending_preload = false;
        verdict_key.clear();
        tex_shown = false;
        tex_needs_restart = false;
        parts = {}; // PSXR next-optimize: the pack's page is the old game's (the converter goes on)
        nudge_pack.clear();
        nudge_name.clear();
        nudge_candidates.clear();
        nudge_active = false;
        pending_optimize.clear();
        pending_remove.clear();
        pack_png.clear();
        ForgetParts();
        if (zip.target != Menu::ZipTarget::Shaders && zip.target != Menu::ZipTarget::LosslessDll) {
            zip = {}; // PSXR next-files: another game: its page goes (Azahar's tid checks)
            zip_question = ZipQuestion::None;
        }
        offers.clear();
        install_failed.clear();
        install_error.clear();
        if (g.console.empty()) {
            PublishWanted();
            return;
        }
        state_path = StatePath(config.data_dir, g.key);
        state = LoadState(state_path);
        LoadCatalogs(false);
        RefreshPacks();
        PublishWanted();
    }

    // ---- The catalogue ----
    void LoadCatalogs(bool again) {
        if (!again && catalog_state == Menu::CatalogState::Ready) {
            return;
        }
        catalog_state = Menu::CatalogState::Loading;
        Publish();
        std::string error;
        const CheatDb::Fetched m = Fetch(Catalog::Url(kCatalogRef, "catalog/mods.json"), Catalog::kMaxBytes);
        std::optional<Catalog::Mods> parsed;
        std::vector<std::string> warnings;
        if (m.status == 200) {
            parsed = Catalog::Parse(m.body, &error, &warnings);
        } else {
            error = m.error;
        }
        const std::string cache = config.data_dir + "/cache/mods.json";
        if (parsed) {
            std::error_code ec;
            fs::create_directories(config.data_dir + "/cache", ec);
            WriteFileAtomic(cache, m.body);
        } else if (const auto cached = ReadFile(cache, Catalog::kMaxBytes)) {
            VR_LOG_WARNING("mods: the catalogue: %s; the copy from before", error.c_str());
            parsed = Catalog::Parse(*cached, nullptr, nullptr);
        }
        for (const std::string& w : warnings) {
            VR_LOG_WARNING("mods: catalogue: %s", w.c_str());
        }
        if (parsed) {
            mods_catalog = std::move(*parsed);
            catalog_state = Menu::CatalogState::Ready;
            VR_LOG_INFO("mods: catalogue: %zu mods (%zu skipped)", mods_catalog.mods.size(),
                        warnings.size());
        } else {
            catalog_state = Menu::CatalogState::Failed;
            VR_LOG_WARNING("mods: catalogue: %s", error.c_str());
        }
        const CheatDb::Fetched t =
            Fetch(Catalog::Url(kCatalogRef, "catalog/textures.json"), Tex::kMaxCatalogBytes);
        std::vector<std::string> tw;
        std::string terr;
        if (t.status == 200) {
            if (auto tc = Tex::ParseCatalog(t.body, &terr, &tw)) {
                VR_LOG_INFO("mods: texture packs: %zu in the catalogue", tc->packs.size());
                downloader.SetCatalog(std::move(*tc));
            } else {
                VR_LOG_WARNING("mods: textures.json: %s", terr.c_str());
            }
        }
    }

    /// The game's entries: by serial (and the PS2's CRC); a game without a serial by its name.
    std::vector<const Catalog::Mod*> Entries() const {
        std::vector<const Catalog::Mod*> out;
        const std::string tag = ConsoleTag(cur.console);
        const std::string bare_title = Bare(cur.title);
        const std::string bare_stem = Bare(fs::path(cur.path).stem().string());
        for (const Catalog::Mod& m : mods_catalog.mods) {
            if (m.console != tag) {
                continue;
            }
            bool fits = false;
            if (!cur_serial.empty()) {
                fits = m.ServesSerial(cur_serial) && (cur.crc.empty() || m.FitsCrc(cur.crc));
            } else {
                const std::string bare = Bare(m.title);
                fits = !bare.empty() && (bare == bare_title || bare == bare_stem);
            }
            if (fits) {
                out.push_back(&m);
            }
        }
        return out;
    }

    // ---- Cheats ----
    struct CheatRef {
        std::string key;  ///< cheats_on's
        std::string name;
        std::string code;
        std::string category;
        bool verified = false;
    };

    std::vector<CheatRef> Cheats() const {
        std::vector<CheatRef> out;
        for (const Catalog::Mod* m : Entries()) {
            if (m->IsCheat() && CodeKindFits(m->kind, cur.console)) {
                out.push_back({"c:" + m->id, m->name, JoinLines(m->lines), "", m->verified});
            }
        }
        for (const CheatDb::Cheat& c : state.downloaded) {
            out.push_back({"d:" + c.name, c.name, c.code, c.category, false});
        }
        return out;
    }

    bool CheatsDownloadable() const {
        return cur.console == "PS1" || cur.console == "PSP";
    }

    void DownloadCheats() {
        if (!CheatsDownloadable() || cheats_state == Menu::DownloadState::Downloading) {
            return;
        }
        cheats_state = Menu::DownloadState::Downloading;
        cheats_status.clear();
        Publish();
        VR_LOG_INFO("mods: downloading cheats");
        const CheatDb::System system =
            cur.console == "PSP" ? CheatDb::System::Psp : CheatDb::System::Ps1;
        const CheatDb::Result r =
            CheatDb::Download(Fetch, system, cur_serial, cur.title, fs::path(cur.path).stem().string());
        // Azahar's Cheats::Online::StatusText, as its other cores show it
        std::string text;
        if (!r.error.empty()) {
            text = "Download failed: " + r.error;
            cheats_state = Menu::DownloadState::Failed;
            cheats_status = Menu::FailureReason(text);
        } else if (!r.found) {
            text = "No cheats for this game";
            cheats_state = Menu::DownloadState::Done;
            cheats_status = text;
        } else {
            int added = 0;
            std::set<std::string> have;
            for (const auto& c : state.downloaded) {
                have.insert(c.name + "\n" + c.code);
            }
            for (const CheatDb::Cheat& c : r.cheats) {
                if (have.insert(c.name + "\n" + c.code).second) {
                    state.downloaded.push_back(c);
                    added++;
                }
            }
            text = added == 0   ? "No new cheats"
                   : added == 1 ? "1 cheat added"
                                : std::to_string(added) + " cheats added";
            if (r.by_name) {
                text += " (Matched by Name)";
            }
            cheats_state = Menu::DownloadState::Done;
            cheats_status = text;
            SaveState(state_path, state);
        }
        VR_LOG_INFO("mods: cheats download: %s (%s, %d not valid)", text.c_str(),
                    r.file.empty() ? "no file" : r.file.c_str(), r.skipped);
    }

    void ToggleCheat(int index) {
        const auto list = Cheats();
        if (index < 0 || index >= static_cast<int>(list.size())) {
            return;
        }
        const CheatRef& c = list[static_cast<std::size_t>(index)];
        const bool on = state.cheats_on.count(c.key) == 0;
        if (on) {
            state.cheats_on.insert(c.key);
        } else {
            state.cheats_on.erase(c.key);
        }
        VR_LOG_INFO("mods: cheat \"%s\" %s", c.name.c_str(), on ? "on" : "off");
        SaveState(state_path, state);
        PublishWanted();
    }

    // ---- Mods ----
    const Catalog::Mod* ModEntry(const std::string& id) const {
        for (const Catalog::Mod* m : Entries()) {
            if (m->id == id && !m->IsCheat()) {
                return m;
            }
        }
        return nullptr;
    }

    /// Why the entry can't be installed here ("" it can).
    std::string Unavailable(const Catalog::Mod& m) const {
        switch (m.kind) {
        case Catalog::Kind::Pnach:
        case Catalog::Kind::Gameshark:
        case Catalog::Kind::Cwcheat:
            return CodeKindFits(m.kind, cur.console) ? "" : "Not Supported";
        case Catalog::Kind::Settings: {
            const std::string emu = EmulatorOf(cur.console);
            for (const auto& s : m.settings) {
                if (s.emulator == emu) {
                    return cur.console == "PS1" ? "" : "Not Supported";
                }
            }
            return "Not Supported";
        }
        case Catalog::Kind::DiscPatch:
            if (m.url.empty() || m.sha256.empty()) {
                return "Only a Browser Can Download It";
            }
            if (!DiscPatch::Patchable(cur.path)) {
                return "Needs the BIN/CUE";
            }
            return "";
        }
        return "Not Supported";
    }

    void InstallMod(const std::string& id) {
        const Catalog::Mod* m = ModEntry(id);
        if (!m || installing || state.mods.count(id) || !Unavailable(*m).empty()) {
            return;
        }
        install_failed.clear();
        install_error.clear();
        if (m->kind != Catalog::Kind::DiscPatch) {
            state.mods[id] = Installed{};
            crash.TurnedOn(cur.console, cur.key, {CrashItem::Kind::Mod, id, m->name}, true);
            VR_LOG_INFO("mods: installed %s", id.c_str());
            SaveState(state_path, state);
            PublishWanted();
            return;
        }
        // A disc patch: the file, checked; then written to the image at the next start.
        installing = true;
        installing_id = id;
        install_cancel = false;
        Publish();
        const std::string dir = config.data_dir + "/patches/" + id;
        std::error_code ec;
        fs::create_directories(dir, ec);
        std::string name = fs::path(m->url).filename().string();
        if (!SafeName(name)) {
            name = "patch";
        }
        const std::string file = dir + "/" + name;
        std::string error = DownloadChecked(m->url, file, m->size, m->sha256);
        installing = false;
        installing_id.clear();
        if (!error.empty()) {
            install_failed = id;
            install_error = error;
            VR_LOG_WARNING("mods: install %s failed: %s", id.c_str(), error.c_str());
            return;
        }
        Installed i;
        i.patch = file;
        i.pending = "apply";
        state.mods[id] = i;
        crash.TurnedOn(cur.console, cur.key, {CrashItem::Kind::Mod, id, m->name}, false);
        SaveState(state_path, state);
        VR_LOG_INFO("mods: %s downloaded: written to the game at its next start", id.c_str());
    }

    /// https only, the size and SHA-256 the catalogue says; a .part resumed. "" done.
    std::string DownloadChecked(const std::string& url, const std::string& file, uint64_t size,
                                const std::string& sha256) {
        if (url.rfind("https://", 0) != 0) {
            return "Not a Secure Link";
        }
        if (fs::exists(file) && FileSha256(file) == Lower(sha256)) {
            return {};
        }
        const std::string part = file + ".part";
        std::error_code ec;
        const uint64_t have = fs::exists(part) ? fs::file_size(part, ec) : 0;
        Http::Request r;
        r.url = url;
        r.file = part;
        r.resume = have;
        r.max_bytes = size ? size + 1 : (256u << 20);
        r.cancel = &install_cancel;
        const Http::Reply reply = Http::Get(r);
        VR_LOG_INFO("mods: GET %s: %d %s (resumed at %llu)", url.c_str(), reply.status,
                    reply.error.c_str(), static_cast<unsigned long long>(have));
        if (reply.cancelled) {
            return "Cancelled";
        }
        if (!reply.error.empty()) {
            return reply.error;
        }
        if (!reply.is_file) {
            return "HTTP " + std::to_string(reply.status);
        }
        if (size && fs::file_size(part, ec) != size) {
            fs::remove(part, ec);
            return "The download does not match the catalog checksum";
        }
        if (FileSha256(part) != Lower(sha256)) {
            fs::remove(part, ec);
            return "The download does not match the catalog checksum";
        }
        fs::rename(part, file, ec);
        return ec ? "Cannot Save the File" : "";
    }

    void SetModActive(const std::string& id, bool on) {
        auto it = state.mods.find(id);
        const Catalog::Mod* m = ModEntry(id);
        if (it == state.mods.end() || !m) {
            return;
        }
        Installed& i = it->second;
        i.active = on;
        if (m->kind == Catalog::Kind::DiscPatch) {
            i.pending = on ? (i.applied ? "" : "apply") : (i.applied ? "remove" : "");
            i.failed.clear();
        }
        if (on) {
            crash.TurnedOn(cur.console, cur.key, {CrashItem::Kind::Mod, id, m->name},
                           m->kind != Catalog::Kind::DiscPatch);
        } else {
            crash.TurnedOff(cur.console, cur.key, CrashItem::Kind::Mod, id);
        }
        VR_LOG_INFO("mods: %s %s", id.c_str(), on ? "on" : "off");
        SaveState(state_path, state);
        PublishWanted();
    }

    void RemoveMod(const std::string& id) {
        auto it = state.mods.find(id);
        if (it == state.mods.end()) {
            return;
        }
        crash.TurnedOff(cur.console, cur.key, CrashItem::Kind::Mod, id);
        Installed& i = it->second;
        if (!i.patch.empty() && i.applied) {
            i.pending = "delete"; // the original back at the next start, then the file goes
            i.active = false;
            VR_LOG_INFO("mods: %s: the original goes back at the next start", id.c_str());
        } else {
            std::error_code ec;
            if (!i.patch.empty()) {
                fs::remove_all(fs::path(i.patch).parent_path(), ec);
            }
            state.mods.erase(it);
            VR_LOG_INFO("mods: removed %s", id.c_str());
        }
        SaveState(state_path, state);
        PublishWanted();
    }

    /// SetGame's: the disc patches waiting for this game, written before its core opens it.
    void ApplyPendingPatches(const Game& g) {
        GameState s = LoadState(StatePath(config.data_dir, g.key));
        bool changed = false;
        for (auto it = s.mods.begin(); it != s.mods.end();) {
            Installed& i = it->second;
            if (i.patch.empty() || i.pending.empty()) {
                ++it;
                continue;
            }
            const std::string restore = config.data_dir + "/restore/" + it->first + ".restore";
            std::error_code ec;
            fs::create_directories(config.data_dir + "/restore", ec);
            DiscPatch::Image image{g.path, {}};
            const auto t0 = std::chrono::steady_clock::now();
            int last = -1;
            const DiscPatch::Progress progress = [&last](int p) {
                if (p / 25 != last / 25) {
                    VR_LOG_INFO("mods: disc patch %d%%", p);
                }
                last = p;
            };
            DiscPatch::Result r;
            const std::string what = i.pending;
            if (what == "apply") {
                DiscPatch::Format f = DiscPatch::Detect(i.patch);
                if (f == DiscPatch::Format::Unknown) {
                    f = DiscPatch::FromName(i.patch);
                }
                r = DiscPatch::Apply(image, i.patch, f, restore, progress, nullptr);
                if (r.status == DiscPatch::Result::Status::Ok ||
                    r.status == DiscPatch::Result::Status::AlreadyApplied) {
                    i.applied = true;
                    i.failed.clear();
                } else {
                    i.failed = r.error.empty() ? "Not Applied" : r.error;
                    i.active = false;
                }
            } else {
                r = DiscPatch::Remove(image, restore, progress, nullptr);
                if (r.status == DiscPatch::Result::Status::Ok) {
                    i.applied = false;
                    i.failed.clear();
                } else {
                    i.failed = r.error.empty() ? "Not Removed" : r.error;
                }
            }
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - t0)
                                     .count();
            VR_LOG_INFO("mods: disc patch %s %s on %s: status %d %s (%lld ms)", it->first.c_str(),
                        what.c_str(), g.path.c_str(), static_cast<int>(r.status), r.error.c_str(), ms);
            i.pending.clear();
            changed = true;
            if (what == "delete" && !i.applied) {
                fs::remove_all(fs::path(i.patch).parent_path(), ec);
                it = s.mods.erase(it);
                continue;
            }
            ++it;
        }
        if (changed) {
            SaveState(StatePath(config.data_dir, g.key), s);
        }
    }

    // ---- Texture packs ----
    /// The game's serial: its key's, else (a CHD's game is keyed by its file name; the catalogue and
    /// the cores' texture folders go by the disc's own serial) read from the CHD.
    static std::string DiscSerial(const Game& g) {
        std::string serial = SerialOf(g.key);
        if (serial.empty() && !g.console.empty() && !g.path.empty()) {
            std::string how;
            serial = SerialOf(ChdSerial(g.path, &how));
            VR_LOG_INFO("mods: %s: serial %s (%s)", g.key.c_str(),
                        serial.empty() ? "none" : serial.c_str(), how.c_str());
        }
        return serial;
    }

    std::optional<Tex::Place> PlaceOf() const { return PlaceFor(cur, cur_serial); }

    std::optional<Tex::Place> PlaceFor(const Game& g, const std::string& serial) const {
        const std::string& root = g.console == "PS2"   ? config.textures_ps2
                                  : g.console == "PSP" ? config.textures_psp
                                                       : config.textures_ps1;
        if (root.empty() || serial.empty()) {
            return std::nullopt;
        }
        Tex::Place p;
        p.textures_root = root;
        p.folder = g.console == "PSP" ? [&] {
            std::string f = serial;
            f.erase(std::remove(f.begin(), f.end(), '-'), f.end());
            return f;
        }()
                                      : serial;
        p.downloads = config.data_dir + "/downloads";
        return p;
    }

    bool HasPackOffers() const {
        const auto place = PlaceOf();
        if (!place) {
            return false;
        }
        const auto list = downloader.ListFor(cur_serial, *place);
        return std::any_of(list.begin(), list.end(), [](const Tex::PackInfo& p) { return !p.unavailable; });
    }

    void RefreshPacks() {
        packs.clear();
        if (const auto place = PlaceOf()) {
            packs = Tex::ListPacks(*place, downloader.GetCatalog());
        }
#ifdef PSXR_OPTIMIZE_PACKS
        // PSXR next-optimize: Azahar's pack_parts' `optimizable` (frame_mods.cpp RefreshPacks): a
        // PNG pack, or an optimized copy, has its page; looked at once a pack (a folder walk)
        std::map<std::string, bool> png;
        for (const Tex::Pack& p : packs) {
            const auto it = pack_png.find(p.id);
            png[p.id] = it != pack_png.end() ? it->second : Optimize::HasPng(p.path);
        }
        pack_png = std::move(png);
        // Azahar's pack_parts: two or more parts have the page; the lists the cores read follow the
        // choices saved in the packs and in the game's list (an update, a new optimized copy)
        pack_parts.clear();
        layers = {};
        layer_rows.clear();
        if (const auto place = PlaceOf(); place && PackParts::OfferedFor(cur.console)) {
            PackLayers::SetCatalog(downloader.GetCatalog());
            layers = PackLayers::Load(*place);
            for (Tex::Pack& p : packs) {
                p.active = layers.IsOn(p.id);
                if (const auto d = layers.data.find(p.id); d != layers.data.end()) {
                    PackParts::SyncList(p.path, d->second.layout, d->second.state);
                    pack_parts[p.id] = {d->second.layout.PartCount(),
                                        PackParts::P::PartsOnText(d->second.layout, d->second.state)};
                }
            }
            PackLayers::SyncCore(*place, layers);
            if (PackLayers::L::Packs(layers.list).size() >= 2) {
                layer_rows = layers.Rows();
            }
        }
        sizes.clear();
        CheckNudge();
#endif
    }

    /// A pack's files changed (an update, a zip): RefreshPacks looks at its parts again.
    void ForgetParts() {
#ifdef PSXR_OPTIMIZE_PACKS
        PackLayers::Forget();
#endif
    }

    void ListOffers() {
        offers.clear();
        if (const auto place = PlaceOf()) {
            offers = downloader.ListFor(cur_serial, *place);
            // A pack only a browser can fetch ("link") has nothing behind its button here: not listed
            offers.erase(std::remove_if(offers.begin(), offers.end(),
                                        [](const Tex::PackInfo& p) { return p.unavailable && !p.installed; }),
                         offers.end());
            std::sort(offers.begin(), offers.end(), Tex::ListedBefore);
        }
    }

    void SelectPack(const std::string& id, bool on) {
        const auto place = PlaceOf();
        if (!place) {
            return;
        }
        const std::vector<Tex::Pack> before = packs;
        for (const Tex::Pack& p : packs) {
            if (p.id != id) {
                continue;
            }
            const Tex::Result r = SetPackOn(*place, p, on);
            VR_LOG_INFO("mods: texture pack %s %s: %s", p.name.c_str(), on ? "on" : "off",
                        r.ok ? "done" : r.error.c_str());
            if (r.ok && on && state.custom_textures != 1) {
                state.custom_textures = 1; // a pack turned on turns Custom Textures on
                SaveState(state_path, state);
            }
            // Azahar's: the change shows from the next start. PPSSPP reads the pack as the game
            // starts; DuckStation reads the folder again now but swaps an image only as the game
            // writes it to VRAM, so what is on screen changes at the next load. PCSX2 looks every
            // texture up again at once (PsxrModsSink).
            tex_needs_restart = r.ok && cur.console != "PS2";
            packs_changed++;
            if (r.ok && on) {
                nudge_candidates.insert(p.id); // PSXR next-optimize: Azahar's, a pack turned on
            }
        }
        RefreshPacks();
        NotePacks(before);
        PublishWanted();
    }

    void DeletePackNow(const std::string& id) {
        const auto place = PlaceOf();
        const std::string other = PairedWith(id); // PSXR next-optimize: the pair's other copy too
        for (const Tex::Pack& p : packs) {
            if ((p.id == id || (!other.empty() && p.id == other)) && place) {
                Tex::Pack gone = p;
#ifdef PSXR_OPTIMIZE_PACKS
                // Off the game's list first, the others stay on. (DeletePack refuses a link out of the library.)
                std::error_code lec;
                if (p.active && p.managed && !Common::FS::IsLink(p.path, lec)) {
                    gone.active = !SetPackOn(*place, p, false).ok;
                }
#endif
                const Tex::Result r = Tex::DeletePack(*place, gone);
                tex_needs_restart |= p.active && cur.console != "PS2";
                if (r.ok) {
                    crash.TurnedOff(cur.console, cur.key, CrashItem::Kind::Pack, p.id);
                } else {
                    TheBus().Toast("Texture Pack Not Deleted");
                }
                VR_LOG_INFO("mods: texture pack %s deleted: %s", p.name.c_str(),
                            r.ok ? "done" : r.error.c_str());
                packs_changed++;
            }
        }
        ForgetParts();
        RefreshPacks();
        ListOffers();
        PublishWanted();
    }

    void StartPack(const std::string& id) {
        const auto place = PlaceOf();
        if (!place || tex_downloading) {
            return;
        }
        if (!downloader.Start(id, cur_serial, *place)) {
            VR_LOG_WARNING("mods: texture packs: download %s did not start", id.c_str());
            return;
        }
        VR_LOG_INFO("mods: texture packs: download %s", id.c_str());
        tex_downloading = true;
        pack_failed.clear();
        pack_error.clear();
    }

    bool PackOnAt(const std::string& folder) const {
        return !folder.empty() && std::any_of(packs.begin(), packs.end(), [&](const Tex::Pack& p) {
            return p.active && fs::path(p.path).filename() == fs::path(folder).filename();
        });
    }

    void PollPack() {
        if (!tex_downloading) {
            return;
        }
        const Tex::State st = downloader.GetState();
        if (st.Busy()) {
            return;
        }
        tex_downloading = false;
        std::string done;
        if (st.phase == Tex::State::Phase::Done) {
            VR_LOG_INFO("mods: texture packs: %s downloaded (%s)", st.pack_id.c_str(),
                        st.installed.c_str());
            PackDownloaded(st.installed); // PSXR next-optimize
            ForgetParts();
            done = st.installed;
        } else if (st.phase == Tex::State::Phase::Failed) {
            VR_LOG_WARNING("mods: texture packs: download %s failed: %s", st.pack_id.c_str(),
                           st.error.c_str());
            pack_failed = st.pack_id;
            pack_error = st.error.empty() ? "Download Failed" : st.error;
        } else {
            VR_LOG_INFO("mods: texture packs: download %s cancelled", st.pack_id.c_str());
        }
        downloader.Acknowledge();
        RefreshPacks();
        ListOffers();
        if (PackOnAt(done)) { // an update of a pack that is on
            PacksTouched();
        }
    }

    // ---- PSXR next-files: Add Cheat (Azahar's FrameCheats::StoreCheat) ----
    /// The cheat goes into the running game's list, on (typed in to be used); a name the list has
    /// gets a number after it (PSXR keeps a cheat's switch by its name).
    void AddCheat(const std::string& text) {
        const std::size_t nl = text.find('\n');
        if (nl == std::string::npos) {
            return;
        }
        std::string name = text.substr(0, nl);
        while (!name.empty() && (name.front() == ' ' || name.back() == ' ')) {
            name = name.front() == ' ' ? name.substr(1) : name.substr(0, name.size() - 1);
        }
        std::string code;
        if (!Menu::CheckCheatName(name).empty() ||
            !Codes::NormalizeTyped(text.substr(nl + 1), cur.console, code).empty()) {
            return;
        }
        std::set<std::string> names;
        for (const CheatRef& c : Cheats()) {
            names.insert(c.name);
        }
        const std::string base = name;
        for (int n = 2; names.count(name) != 0 && n < 1000; ++n) {
            name = base + " (" + std::to_string(n) + ")";
        }
        state.downloaded.push_back({name, code, ""});
        state.cheats_on.insert("d:" + name);
        SaveState(state_path, state);
        VR_LOG_INFO("mods: cheat added (%zu lines): \"%s\"",
                    static_cast<std::size_t>(std::count(code.begin(), code.end(), '\n') + 1), name.c_str());
        PublishWanted();
        TheBus().Toast(Menu::CheatsAddedText(1));
    }

    // ---- PSXR next-files: Install from Zip (Azahar's FrameMods::ZipStart ... ZipCheats) ----
    void ZipStart(int target, bool per_game, const std::string& current_shader) {
        if (zip.working || target < 0 || target > static_cast<int>(Menu::ZipTarget::LosslessDll) ||
            target == static_cast<int>(Menu::ZipTarget::Hand)) {
            return;
        }
        zip = {};
        zip_question = ZipQuestion::None;
        zip.target = static_cast<Menu::ZipTarget>(target);
        zip_per_game = per_game;
        zip.chips = QuickFolders();
        std::string start = zip_folder;
        if (zip.target == Menu::ZipTarget::Shaders) {
            const auto folders = Post::ShaderFolders();
            if (!folders.empty()) {
                std::error_code ec;
                fs::create_directories(folders.front(), ec);
                const std::string sdir = folders.front().lexically_normal().string();
                zip.chips.insert(zip.chips.begin(), {"Shaders", sdir});
                const fs::path cur_file = Post::ResolveCustomShader(current_shader);
                start = !cur_file.empty() && IsDirPath(cur_file.parent_path().string())
                            ? cur_file.parent_path().lexically_normal().string()
                            : sdir;
            }
        }
        if (zip.target == Menu::ZipTarget::LosslessDll) { // Steam's Lossless Scaling first
            const std::string lossless = LosslessScalingFolder();
            if (!lossless.empty()) {
                zip.chips.insert(zip.chips.begin(), {"Lossless Scaling", lossless});
                start = lossless;
            }
        }
        if (!IsDirPath(start)) {
            start = zip.chips.empty() ? std::string("/") : zip.chips.front().path; // Downloads
        }
        VR_LOG_INFO("mods: zip: browser opened");
        zip.open = true;
        zip.browse = true;
        ZipBrowse(start);
    }

    void ZipBrowse(const std::string& folder_in) {
        if (!zip.open || folder_in.empty() || !fs::path(folder_in).is_absolute()) {
            return;
        }
        fs::path at = fs::path(folder_in).lexically_normal();
        if (at.has_relative_path() && !at.has_filename()) {
            at = at.parent_path(); // the slash at the end
        }
        const std::string folder = at.string();
        zip.folder = folder;
        zip.folder_text = FolderText(folder);
        zip.can_go_up = at.has_relative_path(); // not at "/", or at a drive
        zip.error.clear();
        const Listing listing = ListFolder(folder, zip.target); // quick: a folder, 1000 at most
        zip.loading = false;
        zip.entries = listing.entries;
        if (listing.ok) {
            zip_folder = folder;
        } else {
            zip.error = "Can't Open the Folder";
        }
        VR_LOG_INFO("mods: zip: %s: %zu entries%s", zip.folder_text.c_str(), zip.entries.size(),
                    listing.ok ? "" : " (can't open)");
    }

    void ZipPick(const std::string& path) {
        if (!zip.open || zip.working || path.empty()) {
            return;
        }
        switch (zip.target) {
        case Menu::ZipTarget::Cheats:
            return ZipCheats(path);
        case Menu::ZipTarget::Shaders:
            return ZipShader(path);
        case Menu::ZipTarget::LosslessDll:
            return ZipLosslessDll(path);
        case Menu::ZipTarget::Textures:
        case Menu::ZipTarget::Mods:
            return ZipPack(path, false);
        default:
            return;
        }
    }

    void ZipFail(const std::string& error) {
        zip.working = false;
        zip.error = error;
    }

    void ZipDoneClose() {
        zip.working = false;
        zip.open = false;
        zip.error.clear();
        zip.file.clear();
    }

    /// Install from Zip on Download Packs or Install Mods: PSXR's archives are texture packs (its
    /// mods are the catalogue's codes, settings and disc patches); one for the running game.
    void ZipPack(const std::string& path, bool replace) {
        const auto place = PlaceOf();
        zip.working = true;
        zip.phase = replace ? "Installing" : "Unpacking";
        zip.file = fs::path(path).filename().string();
        zip.error.clear();
        zip.choices.clear();
        if (!place || cur.console.empty()) {
            return ZipFail("Choose a Game First");
        }
        Publish();
        VR_LOG_INFO("mods: zip: unpacking %s", zip.file.c_str());
        const Tex::LocalInstall out = Tex::InstallLocalPack(path, *place, Tex::StyleOf(EmulatorOf(cur.console)), replace);
        switch (out.result) {
        case Tex::LocalInstall::Result::Ok:
            VR_LOG_INFO("mods: zip: installed %s", out.folder.c_str());
            ZipDoneClose();
            packs_changed++;
            ForgetParts();
            RefreshPacks();
            if (PackOnAt(out.folder)) { // replaced while it is on
                PacksTouched();
            }
            TheBus().Toast("Texture Pack Installed");
            return;
        case Tex::LocalInstall::Result::Conflict:
            // Never replaced silently: ask
            VR_LOG_INFO("mods: zip: %s conflicts with %s", zip.file.c_str(), out.name.c_str());
            zip.working = false;
            zip_question = ZipQuestion::ReplacePack;
            zip_pending = path;
            zip.dialog = {Menu::ModsDialogKind::Replace, zip.file, out.name};
            return;
        case Tex::LocalInstall::Result::Error:
            VR_LOG_WARNING("mods: zip: %s not installed: %s", zip.file.c_str(), out.error.c_str());
            return ZipFail(out.error == "No textures found"
                               ? std::string(zip.target == Menu::ZipTarget::Mods ? "Not a Texture Pack or Mod"
                                                                                 : "No Textures Found")
                               : ShortError(out.error));
        }
    }

    void ZipAnswer(bool yes) {
        const ZipQuestion q = std::exchange(zip_question, ZipQuestion::None);
        zip.dialog = {};
        if (q == ZipQuestion::ReplacePack && yes && !zip_pending.empty()) {
            ZipPack(std::exchange(zip_pending, {}), true);
            return;
        }
        zip_pending.clear(); // Cancel: nothing changes
    }

    void ZipShader(const std::string& path) {
        TheBus().PickShader({path, zip_per_game}); // the shell keeps it (vr_shell.cpp)
        ZipDoneClose();
        const std::string fname = fs::path(path).filename().string();
        VR_LOG_INFO("mods: custom shader selected: %s", path.c_str());
        TheBus().Toast("Shader: " + fname, false);
    }

    // Import Lossless.dll: checked and copied off this thread (dll_files.h), then the page closes
    // and a toast says how it went.
    void ZipLosslessDll(const std::string& path) {
        if (lossless_importing) {
            return;
        }
        lossless_importing = true;
        lossless_file = path;
        VR_LOG_INFO("mods: zip: Lossless.dll picked");
        FrameGen::ImportLosslessDllAsync(path);
    }

    void PollLosslessImport() {
        if (!lossless_importing) {
            return;
        }
        bool done = false;
        const FrameGen::LosslessImport result = FrameGen::LastImport(&done);
        if (!done) {
            return;
        }
        lossless_importing = false;
        const bool ok = result == FrameGen::LosslessImport::Imported;
        VR_LOG_INFO("mods: zip: Lossless.dll import: %s", FrameGen::LosslessImportToast(result));
        if (ok) {
            zip.open = false;
            zip.file.clear();
            zip.error.clear();
        } else { // the page stays, saying why
            zip.file = fs::path(lossless_file).filename().string();
            zip.error = FrameGen::LosslessImportToast(result);
        }
        TheBus().Toast(FrameGen::LosslessImportToast(result), !ok);
    }

    /// Install Cheat File: a cheat file is read as it is; an archive unpacked and its cheat file
    /// taken. The cheats whose names the game's list does not have yet are added, off.
    void ZipCheats(const std::string& path) {
        if (cur.console.empty()) {
            return;
        }
        zip.working = true;
        zip.phase = IsCheatFileName(path) ? "Reading" : "Unpacking";
        zip.file = fs::path(path).filename().string();
        zip.error.clear();
        zip.choices.clear();
        Publish();
        VR_LOG_INFO("mods: zip: cheat file %s", zip.file.c_str());
        constexpr std::uintmax_t kMaxText = 4u << 20;
        std::string text, name, error;
        const auto read_text = [&](const fs::path& p) {
            std::error_code ec;
            const auto size = fs::file_size(p, ec);
            if (ec || size > kMaxText) {
                error = ec ? "Can't Read the File" : "File Too Large";
                return;
            }
            const auto bytes = ReadFile(p.string(), kMaxText);
            if (!bytes) {
                error = "Can't Read the File";
                return;
            }
            text = *bytes;
            name = p.stem().string();
        };
        if (IsCheatFileName(path)) {
            read_text(path);
        } else {
            const fs::path work = fs::path(config.data_dir) / "cache" / ".cheats.x";
            std::error_code ec;
            fs::remove_all(work, ec);
            const std::string err = Archive::Extract(path, work.string(), 64ull << 20, nullptr, nullptr);
            if (!err.empty()) {
                error = ShortError(err);
            } else {
                // The cheat file: the only one, else one named for the game's serial, else the first
                std::vector<fs::path> found;
                for (fs::recursive_directory_iterator it(work, ec), end; !ec && it != end; it.increment(ec)) {
                    if (it->is_regular_file(ec) && IsCheatFileName(it->path().filename().string())) {
                        found.push_back(it->path());
                    }
                }
                std::sort(found.begin(), found.end());
                fs::path pick;
                for (const fs::path& f : found) {
                    if (!cur_serial.empty() && f.stem().string().find(cur_serial) != std::string::npos) {
                        pick = f;
                    }
                }
                if (pick.empty() && !found.empty()) {
                    pick = found.front();
                }
                if (pick.empty()) {
                    error = "No Cheat File in the Zip";
                } else {
                    read_text(pick);
                    name = fs::path(path).stem().string(); // the zip's name for a plain list
                }
            }
            fs::remove_all(work, ec);
        }
        if (!error.empty()) {
            VR_LOG_INFO("mods: zip: %s: %s", zip.file.c_str(), error.c_str());
            return ZipFail(error);
        }
        std::vector<Codes::FileCheat> parsed;
        int skipped = 0;
        if (Codes::IsChtText(text) && (cur.console == "PS1" || cur.console == "PSP")) {
            const CheatDb::ChtParse cht =
                CheatDb::ParseCht(text, cur.console == "PSP" ? CheatDb::System::Psp : CheatDb::System::Ps1);
            for (const CheatDb::Cheat& c : cht.cheats) {
                parsed.push_back({c.name, c.code});
            }
            skipped = cht.skipped;
        } else {
            const Codes::FileCheats f = Codes::ParseCheatFile(text, cur.console, name);
            parsed = f.cheats;
            skipped = f.skipped;
        }
        if (parsed.empty()) {
            return ZipFail("No Cheats in This File");
        }
        std::set<std::string> names;
        for (const CheatRef& c : Cheats()) {
            names.insert(c.name);
        }
        int added = 0;
        for (const Codes::FileCheat& c : parsed) {
            if (!names.insert(c.name).second) {
                continue; // the game has it already
            }
            state.downloaded.push_back({c.name, c.code, ""});
            added++;
        }
        if (added > 0) {
            SaveState(state_path, state);
        }
        VR_LOG_INFO("mods: zip: %d cheats added from %s (%d skipped)", added, zip.file.c_str(), skipped);
        ZipDoneClose();
        TheBus().Toast(Menu::CheatsAddedText(added));
    }

    // ---- What the menu sent ----
    void Handle(const Request& r) {
        VR_LOG_INFO("mods: %s %s %d", CommandName(r.command), r.text.c_str(), r.value);
        switch (r.command) { // PSXR next-files: Install from Zip (Graphics' shader and DLL: no game)
        case Command::InstallFromZip:
            return ZipStart(r.value & 0xff, (r.value & kZipPerGame) != 0, r.text);
        case Command::ZipBrowse:
            return ZipBrowse(r.text);
        case Command::ZipPick:
            return ZipPick(r.text);
        case Command::ZipChoose:
            return; // PSXR's archives are for the running game: no choice of game
        case Command::ZipDialog:
            return ZipAnswer(r.value != 0);
        case Command::ZipClose:
            if (!zip.working) {
                zip = {};
            }
            return;
        default:
            break;
        }
        if (cur.console.empty()) {
            return;
        }
        switch (r.command) {
        case Command::ToggleCheat:
            ToggleCheat(r.value);
            break;
        case Command::DownloadCheats:
            DownloadCheats();
            break;
        case Command::LoadModCatalog:
            LoadCatalogs(catalog_state == Menu::CatalogState::Failed);
            break;
        case Command::InstallMod:
            InstallMod(r.text);
            break;
        case Command::CancelModInstall:
            install_cancel = true;
            break;
        case Command::SetModActive:
            SetModActive(r.text, r.value != 0);
            break;
        case Command::RemoveMod:
            RemoveMod(r.text);
            break;
        case Command::ModsDialog:
            mods_dialog = {};
            break;
        case Command::TexturesShown:
            tex_shown = true;
            ListOffers();
            break;
        case Command::LoadPackDownloads:
            ListOffers();
            break;
        case Command::DownloadPack:
            for (const Tex::PackInfo& p : offers) {
                if (p.id != r.text) {
                    continue;
                }
                if (p.size > 1000000000ull) { // Azahar's: a big one asks first
                    pending_pack = p.id;
                    pending_delete.clear();
                    pending_preload = false;
                    tex_dialog = {Menu::ModsDialogKind::BigDownload, p.name, Tex::SizeText(p.size)};
                } else {
                    StartPack(p.id);
                }
            }
            break;
        case Command::CancelPackDownload:
            downloader.Cancel();
            break;
        case Command::DeletePack:
            for (const Tex::Pack& p : packs) {
                if (p.id == r.text && p.managed) {
                    if (OptimizeHolds(p.id)) { // PSXR next-optimize: Azahar's PacksBusy
                        VR_LOG_WARNING("mods: texture packs: not deleting %s: in use", p.path.c_str());
                        TheBus().Toast("Texture Pack Not Deleted");
                        break;
                    }
                    pending_delete = p.id;
                    pending_pack.clear();
                    pending_preload = false;
                    pending_optimize.clear();
                    pending_remove.clear();
                    Menu::DeletePackText text;
                    const std::string other = PairedWith(p.id);
                    text.both = !other.empty(); // PSXR next-optimize: Azahar's texrow
                    // Azahar's PackOriginOf: a pack without a download marker can't be fetched again
                    if (!Tex::ReadMarker(p.path) && (other.empty() || !Tex::ReadMarker(other))) {
                        text.origin = Menu::PackOrigin::Own;
                    }
                    tex_dialog = {Menu::ModsDialogKind::DeletePack, p.name, Menu::DeletePackBody(text)};
                }
            }
            break;
        case Command::SelectTexturePack:
            SelectPack(r.text, r.value != 0);
            break;
        case Command::TexturesDialog: {
            const std::string pack = std::exchange(pending_pack, {});
            const std::string del = std::exchange(pending_delete, {});
            const bool preload = std::exchange(pending_preload, false);
            const std::string optimize = std::exchange(pending_optimize, {}); // PSXR next-optimize
            const std::string remove = std::exchange(pending_remove, {});
            tex_dialog = {};
            if (r.value != 0 && !pack.empty()) {
                StartPack(pack);
            } else if (r.value != 0 && !del.empty()) {
                DeletePackNow(del);
            } else if (r.value != 0 && !optimize.empty()) {
                OptimizeStart(optimize);
            } else if (r.value != 0 && !remove.empty()) {
                RemoveOriginalDo(remove);
            } else if (preload) {
                VR_LOG_INFO("mods: Preload Textures?: %s", r.value != 0 ? "Turn On" : "Cancel");
                if (r.value != 0) {
                    SetPreload(true);
                }
            }
            break;
        }
        case Command::AskPreload:
            AskPreload();
            break;
        case Command::Preload:
            SetPreload(r.value != 0);
            break;
        case Command::CustomTextures:
            textures_off_for_memory = false; // PSXR next-memory: the player's own choice again
            state.custom_textures = r.value != 0 ? 1 : 0;
            SaveState(state_path, state);
            tex_needs_restart = cur.console != "PS2"; // as SelectPack
            PublishWanted();
            break;
        case Command::OpenUrl:
            break; // no link is shown (NoLink)
        case Command::AddCheat:
            AddCheat(r.text);
            break;
        // PSXR next-optimize: Azahar's Optimize for Frame (frame_mods.cpp's MenuCommand cases)
        case Command::OpenTextureParts:
            OpenParts(r.text);
            break;
        case Command::OptimizePack:
            OptimizeAsk(r.text);
            break;
        case Command::OptimizeStop:
            OptimizeStop();
            break;
        case Command::UseOriginalPack:
            UseOriginal(r.text);
            break;
        case Command::RemoveOriginalPack:
            RemoveOriginalAsk(r.text);
            break;
        case Command::TexturePart:
            PartClicked(r.value);
            break;
        case Command::MoveTexturePart:
            MovePart(r.value, r.text == "up" ? -1 : 1);
            break;
        case Command::TexturePartsAll:
            AllParts(r.value != 0);
            break;
        case Command::TextureLayer:
            LayerChanged(r.value, 0);
            break;
        case Command::MoveTextureLayer:
            LayerChanged(r.value, r.text == "up" ? -1 : 1);
            break;
        case Command::TurnBackOn:
            TurnBackOn(r.value != 0);
            break;
        default:
            break;
        }
    }

    void Poll() {
        PollPack();
        PollLosslessImport();
        PollOptimize(); // PSXR next-optimize
    }

    // ---- PSXR next-optimize: Optimize for Frame (Azahar's citra_qt/frame_mods_optimize.cpp) ----
    // The converter is Azahar's (core/custom_tex/convert.h): worker threads of its own at the lowest
    // CPU and disk priority, two while a game runs, that only read the pack and write its copy
    // "<pack>-astc4x4" beside it in the library (never the folder the game reads). It goes on when
    // the menu closes; Stop ends it, and Optimize carries on from there. When it is done the copy
    // is the game's pack at once (Azahar's waits for the next start; PCSX2 looks every texture up
    // again: PsxrModsSink; a PS1 or PSP game asks for its restart, as when a pack is turned on); Use
    // Original does the same the other way. Azahar's queued calls to the
    // GUI thread are the mail below, which this thread reads every 250 ms while something runs.
    // Every console (their cores read ASTC KTX files; optimize_packs.h), not on Android.

    bool OptimizeBusy() const {
#ifdef PSXR_OPTIMIZE_PACKS
        return optimize_converter != nullptr || !optimize_checking.empty() || removing;
#else
        return false;
#endif
    }

    /// The pack is converted from or to now (Azahar's PacksBusy, the converter's part).
    bool OptimizeHolds(const std::string& id) const {
#ifdef PSXR_OPTIMIZE_PACKS
        if (optimize_png.empty() && optimize_checking.empty()) {
            return false;
        }
        const std::string c = Optimize::Canon(id);
        for (const std::string& png : {optimize_png, optimize_checking}) {
            if (!png.empty() && (c == png || c == Optimize::Canon(CustomTex::Optimize::OptimizedPath(png)))) {
                return true;
            }
        }
#endif
        (void)id;
        return false;
    }

    /// The other pack of the row's pair, listed too ("" none): Azahar's Layers partners.
    std::string PairedWith(const std::string& id) const {
#ifdef PSXR_OPTIMIZE_PACKS
        for (const Optimize::PackRow& r : Optimize::PackRows(packs)) {
            if (r.other && (packs[r.shown].id == id || packs[*r.other].id == id)) {
                return packs[r.shown].id == id ? packs[*r.other].id : packs[r.shown].id;
            }
        }
#endif
        (void)id;
        return {};
    }

    /// A pack's download, done: Azahar's update (a copy of the version before is stale) and nudge.
    void PackDownloaded(const std::string& folder) {
#ifdef PSXR_OPTIMIZE_PACKS
        const std::string c = Optimize::Canon(folder);
        nudge_candidates.insert(c);
        const std::string copy = CustomTex::Optimize::OptimizedPath(c);
        if (CustomTex::Optimize::IsOptimized(copy) && !CustomTex::Optimize::IsStale(copy)) {
            VR_LOG_INFO("mods: optimize: %s is of the version before", copy.c_str());
            CustomTex::Optimize::MarkStale(copy, true);
        }
#endif
        (void)folder;
    }

    void NudgeOptimizeActive() {
#ifdef PSXR_OPTIMIZE_PACKS
        nudge_active = true;
        CheckNudge();
#endif
    }

#ifdef PSXR_OPTIMIZE_PACKS
    /// What the workers hand to this thread (Azahar's QMetaObject::invokeMethod to the GUI thread).
    struct OptimizeMail {
        struct Estimated {
            std::string png;
            std::optional<CustomTex::Convert::Estimate> estimate;
            std::string error;
        };
        struct Removed {
            std::string optimized, png, key, error;
        };
        std::mutex mutex;
        std::optional<CustomTex::Convert::Progress> progress;
        std::optional<CustomTex::Convert::Result> result;
        std::optional<Estimated> estimated;
        std::optional<Removed> removed;
        // The quit (OptimizeQuit, from atexit): the converter running and whether its Run returned
        std::shared_ptr<CustomTex::Convert::Converter> running;
        bool finished = true;
        std::condition_variable finished_cv;
    };

    bool OptimizeOffered() const {
        return Optimize::OfferedFor(cur.console);
    }

    int OptimizeJobs() const {
        namespace Conv = CustomTex::Convert;
        return Conv::JobsFor(Conv::UsableCpus(), !cur.console.empty(), TheBus().MenuOpen());
    }

    const Tex::Pack* PackById(const std::string& id) const {
        for (const Tex::Pack& p : packs) {
            if (p.id == id) {
                return &p;
            }
        }
        return nullptr;
    }

    const Tex::Pack* PackByPath(const std::string& path) const {
        const std::string c = Optimize::Canon(path);
        for (const Tex::Pack& p : packs) {
            if (p.id == c || Optimize::Canon(p.path) == c) {
                return &p;
            }
        }
        return nullptr;
    }

    /// Azahar's Format::Png (RefreshPacks looks once a pack).
    bool PackPng(const std::string& id) const {
        const auto it = pack_png.find(id);
        return it != pack_png.end() && it->second;
    }

    /// Azahar's PackSizeText: the folder's size ("4.7 GB"), "" unknown. Walked once (sizes).
    std::string PackSizeText(const std::string& path) const {
        const std::string c = Optimize::Canon(path);
        auto it = sizes.find(c);
        if (it == sizes.end()) {
            it = sizes.emplace(c, Optimize::FolderBytes(c)).first;
        }
        return it->second ? Menu::SizeText(it->second) : std::string{};
    }

    uint64_t PackBytes(const std::string& path) const {
        PackSizeText(path);
        const auto it = sizes.find(Optimize::Canon(path));
        return it != sizes.end() ? it->second : 0;
    }

    /// Azahar's ActiveLink: what the running game reads, asked about a pair's original: that pack when it is
    /// one of those on, else the link to the top one (Place::Load).
    std::string ActiveLink(const std::string& png) const {
        if (const Tex::Pack* p = png.empty() ? nullptr : PackByPath(png); p != nullptr && p->active) {
            return p->path;
        }
        const auto place = PlaceOf();
        return place ? place->Load() : std::string{};
    }

    // ---- Enabled Textures (Azahar's Id::TextureLayer, LayerUp, LayerDown; pack_layers.h) ----

    /// A row of the list: its checkbox (`delta` 0), or one place up (-1) or down (1).
    void LayerChanged(int row, int delta) {
        const auto place = PlaceOf();
        if (!place || row < 0 || row >= static_cast<int>(layer_rows.size())) {
            return;
        }
        const PackLayers::L::Entry shown{layer_rows[static_cast<std::size_t>(row)].pack,
                                         layer_rows[static_cast<std::size_t>(row)].key};
        PackLayers::L::Game g = PackLayers::Load(*place);
        const auto it = std::find(g.list.entries.begin(), g.list.entries.end(), shown);
        if (it == g.list.entries.end()) {
            RefreshPacks(); // the list changed meanwhile
            return;
        }
        const std::size_t index = static_cast<std::size_t>(it - g.list.entries.begin());
        if (!(delta == 0 ? g.Toggle(index) : g.Move(index, delta))) {
            return;
        }
        // The pack's own choices changed too: its optimized copy or original has the same, and its page
        // when it is open (as PartsChanged)
        for (const std::string& id : std::set<std::string>(g.dirty)) {
            const auto d = g.data.find(id);
            if (d == g.data.end()) {
                continue;
            }
            const std::string other = PairedWith(id);
            if (const Tex::Pack* partner = other.empty() ? nullptr : PackById(other)) {
                PackParts::Write(partner->path, d->second.layout, d->second.state);
            }
            if (!parts.rows.empty() && !parts.pack_id.empty() && (parts.pack_id == id || parts.pack_id == other)) {
                parts_state = d->second.state;
                BuildPartRows();
            }
        }
        const Tex::Result r = PackLayers::Save(*place, g);
        std::string order;
        for (const auto& e : g.list.entries) {
            order += (order.empty() ? "" : ", ") + fs::path(e.pack).filename().string() +
                     (e.key.empty() ? "" : "/" + e.key);
        }
        VR_LOG_INFO("mods: enabled textures: row %d %s: %s; top first: %s", row,
                    delta == 0 ? "clicked" : delta < 0 ? "up" : "down", r.ok ? "done" : r.error.c_str(),
                    order.c_str());
        if (!r.ok) {
            TheBus().Toast("Texture Pack Not Changed");
        }
        RefreshPacks();
        PacksTouched();
    }

    // ---- A pack's parts: Azahar's Customize page (citra_qt/frame_mods.cpp 1370-1600; pack_parts.h) ----

    void BuildPartRows() {
        const P::Layout& l = parts_layout;
        const P::State& st = parts_state;
        Menu::TexturePartsModel& m = parts;
        m.loading = false;
        m.rows.clear();
        part_actions.clear();
        m.note = P::AnyConflicts(l);
        m.all_buttons = std::any_of(l.groups.begin(), l.groups.end(),
                                    [](const P::Group& g) { return g.kind != P::Kind::Choice; });
        const auto [on_textures, on_bytes] = P::TotalsOn(l, st);
        m.rest = Menu::JoinDetail({P::CountText(on_textures, "Texture On", "Textures On"),
                                   P::SizeText(on_bytes)});
        const auto preview = [this](Menu::TexturePartRow& row, const std::string& key) {
            if (const auto it = part_previews.find(key); it != part_previews.end()) {
                row.preview = it->second;
                row.preview_px = PackParts::kPreviewPx;
            }
        };
        const std::vector<std::size_t> order = P::Order(l, st);
        for (std::size_t pos = 0; pos < order.size(); pos++) {
            const std::size_t gi = order[pos];
            const P::Group& g = l.groups[gi];
            const bool arrows = P::CanMove(l, g);
            const auto with_arrows = [&](Menu::TexturePartRow& row) {
                row.arrows = arrows;
                row.up = arrows && pos > 0;
                row.down = arrows && pos + 1 < order.size();
            };
            Menu::TexturePartRow row;
            switch (g.kind) {
            case P::Kind::Single:
                row.kind = Menu::PartRowKind::Check;
                row.name = g.name;
                row.detail = P::PartDetail(l, g.parts[0]);
                row.value = P::IsOn(l, st, g, g.parts[0]) ? 2 : 0;
                preview(row, g.parts[0].key);
                with_arrows(row);
                m.rows.push_back(std::move(row));
                part_actions.push_back({PartAction::Kind::Part, gi, g.parts[0].key});
                break;
            case P::Kind::Folder:
                row.kind = Menu::PartRowKind::Folder;
                row.name = g.name;
                row.detail = P::GroupDetail(l, g);
                row.value = P::GroupValue(l, st, g);
                with_arrows(row);
                m.rows.push_back(std::move(row));
                part_actions.push_back({PartAction::Kind::Folder, gi, {}});
                for (const P::Part& p : g.parts) {
                    Menu::TexturePartRow child;
                    child.kind = Menu::PartRowKind::Check;
                    child.name = p.name;
                    child.detail = P::PartDetail(l, p);
                    child.value = P::IsOn(l, st, g, p) ? 2 : 0;
                    child.child = true;
                    preview(child, p.key);
                    m.rows.push_back(std::move(child));
                    part_actions.push_back({PartAction::Kind::Part, gi, p.key});
                }
                break;
            case P::Kind::Choice: {
                row.kind = Menu::PartRowKind::ChoiceTitle;
                row.name = g.name;
                with_arrows(row);
                m.rows.push_back(std::move(row));
                part_actions.push_back({});
                const std::string chosen = P::Chosen(l, st, g);
                Menu::TexturePartRow off;
                off.kind = Menu::PartRowKind::ChoiceOff;
                off.name = "Off";
                off.value = chosen.empty() ? 2 : 0;
                m.rows.push_back(std::move(off));
                part_actions.push_back({PartAction::Kind::Choose, gi, {}});
                for (const P::Part& p : g.parts) {
                    Menu::TexturePartRow choice;
                    choice.kind = Menu::PartRowKind::Choice;
                    choice.name = p.name;
                    choice.detail = P::PartDetail(l, p);
                    choice.value = p.key == chosen ? 2 : 0;
                    preview(choice, p.key);
                    m.rows.push_back(std::move(choice));
                    part_actions.push_back({PartAction::Kind::Choose, gi, p.key});
                }
                break;
            }
            }
        }
    }

    void PartClicked(int row) {
        if (row < 0 || row >= static_cast<int>(part_actions.size()) || parts.loading) {
            return;
        }
        const PartAction a = part_actions[static_cast<std::size_t>(row)];
        if (a.group >= parts_layout.groups.size()) {
            return;
        }
        const P::Group& g = parts_layout.groups[a.group];
        switch (a.kind) {
        case PartAction::Kind::Part: {
            const P::Part* p = parts_layout.FindPart(a.key);
            if (!p) {
                return;
            }
            P::SetPart(parts_state, parts_layout, a.key, !P::IsOn(parts_layout, parts_state, g, *p));
            break;
        }
        case PartAction::Kind::Folder:
            P::SetGroup(parts_state, parts_layout, g, P::GroupValue(parts_layout, parts_state, g) != 2);
            break;
        case PartAction::Kind::Choose:
            P::Choose(parts_state, parts_layout, g, a.key);
            break;
        case PartAction::Kind::None:
            return;
        }
        PartsChanged();
    }

    void MovePart(int row, int delta) {
        if (row < 0 || row >= static_cast<int>(part_actions.size()) || parts.loading) {
            return;
        }
        // The row's group: a choice's title row has no action of its own, the next row does.
        std::size_t at = static_cast<std::size_t>(row);
        while (at < part_actions.size() && part_actions[at].kind == PartAction::Kind::None) {
            at++;
        }
        if (at >= part_actions.size() || part_actions[at].group >= parts_layout.groups.size()) {
            return;
        }
        P::Move(parts_state, parts_layout,
                               parts_layout.groups[part_actions[at].group].key, delta);
        PartsChanged();
    }

    void AllParts(bool on) {
        if (parts.loading || parts_layout.groups.empty()) {
            return;
        }
        P::SetAll(parts_state, parts_layout, on);
        PartsChanged();
    }

    /// Azahar's PartsChanged: saved in the pack (its optimized copy or original too), read by the core now
    /// (PCSX2) or at the next start.
    void PartsChanged() {
        const Tex::Pack* pack = PackById(parts.pack_id);
        const std::string path = pack ? pack->path : std::string{};
        if (path.empty() || !PackParts::Write(path, parts_layout, parts_state)) {
            VR_LOG_WARNING("mods: texture parts: cannot save %s", path.c_str());
            TheBus().Toast("Texture Pack Not Changed");
            return;
        }
        const std::string other = PairedWith(parts.pack_id);
        const Tex::Pack* partner = other.empty() ? nullptr : PackById(other);
        if (partner != nullptr) {
            PackParts::Write(partner->path, parts_layout, parts_state);
        }
        const auto [on, all] = P::CountOn(parts_layout, parts_state);
        VR_LOG_INFO("mods: texture parts: %d of %d parts on in %s", on, all, path.c_str());
        BuildPartRows();
        pack_parts[parts.pack_id].on_text = P::PartsOnText(parts_layout, parts_state);
        if (pack->active || (partner != nullptr && partner->active)) {
            if (const auto place = PlaceOf()) { // the game's list follows the pack's order
                PackLayers::L::Game g = PackLayers::Load(*place);
                g.PackChanged(pack->active ? pack->id : partner->id, parts_state);
                PackLayers::Save(*place, g);
            }
            RefreshPacks(); // (`pack` is another's now)
            PacksTouched();
        }
    }

    void OpenParts(const std::string& pack_id) {
        const Tex::Pack* pack = PackById(pack_id);
        if (pack == nullptr) {
            return;
        }
        parts = {};
        parts.pack_id = pack_id;
        parts.title = pack->name;
        // Azahar's pack.json author; PSXR's: the catalogue's (Download Packs' rows), when it has it
        const std::string other = PairedWith(pack_id);
        const Tex::Pack* partner = other.empty() ? nullptr : PackById(other);
        for (const Tex::PackInfo& o : offers) {
            if (o.installed && (o.folder == pack->path || (partner && o.folder == partner->path))) {
                parts.author = o.author;
            }
        }
        part_actions.clear();
        parts_layout = {};
        parts_state = {};
        part_previews.clear();
        if (const auto it = pack_parts.find(pack_id); it != pack_parts.end() && it->second.count >= 2) {
            parts.loading = true;
            Publish(); // a big pack's folders and pictures take a moment
            PackParts::Pack read = PackParts::Read(
                pack->path, pack->optimized && partner ? partner->path : std::string{}, true, cur.console == "PS2");
            parts_layout = std::move(read.layout);
            parts_state = std::move(read.state);
            part_previews = std::move(read.previews);
            VR_LOG_INFO("mods: texture parts: %s has %zu parts in %zu groups", pack->path.c_str(),
                        parts_layout.PartCount(), parts_layout.groups.size());
            BuildPartRows();
        }
        if (nudge_pack == pack_id) { // answered
            nudge_pack.clear();
            nudge_name.clear();
        }
    }

    void OptimizeAsk(const std::string& pack_id) {
        namespace CO = CustomTex::Optimize;
        const Tex::Pack* pack = PackById(pack_id);
        if (pack == nullptr || optimize_converter || !optimize_checking.empty() || !OptimizeOffered()) {
            return;
        }
        const CO::Pair pair = CO::PairOf(pack->path, PackPng(pack->id));
        if (pair.png.empty()) {
            VR_LOG_WARNING("mods: optimize: %s cannot be converted (not a PNG pack)", pack->path.c_str());
            optimize_states[Optimize::Canon(pack->path)] = {Menu::OptimizeState::Failed, {}, 0, 0, -1, {},
                                                            "Not a PNG Pack"};
            return;
        }
        const std::string png = Optimize::Canon(pair.png);
        optimize_checking = png;
        // How much there is, from the PNG headers (a second or two for a big pack), off this thread.
        const std::shared_ptr<OptimizeMail> mail = optimize_mail;
        std::thread([this, mail, png, console = cur.console] {
            OptimizeMail::Estimated e;
            e.png = png;
            e.estimate = CustomTex::Convert::EstimatePack(Optimize::RequestFor(console, png), &e.error);
            {
                std::lock_guard lock{mail->mutex};
                mail->estimated = std::move(e);
            }
            Wake();
        }).detach();
    }

    void OptimizeEstimated(const OptimizeMail::Estimated& e) {
        optimize_checking.clear();
        if (!e.estimate) {
            VR_LOG_WARNING("mods: optimize: the estimate of %s failed: %s", e.png.c_str(), e.error.c_str());
            optimize_states[e.png] = {Menu::OptimizeState::Failed, {}, 0, 0, -1, {}, "Pack Not Readable"};
            return;
        }
        VR_LOG_INFO("mods: optimize: %s has %llu textures, about %llu bytes as ASTC", e.png.c_str(),
                    static_cast<unsigned long long>(e.estimate->textures),
                    static_cast<unsigned long long>(e.estimate->total_bytes));
        pending_optimize = e.png;
        pending_pack.clear();
        pending_delete.clear();
        pending_preload = false;
        pending_remove.clear();
        tex_dialog = {Menu::ModsDialogKind::Optimize, Menu::CountWithCommas(e.estimate->textures),
                      "About " + Menu::SizeText(e.estimate->total_bytes)};
        tex_dialog.replaces = CustomTex::Optimize::IsStale(CustomTex::Optimize::OptimizedPath(e.png));
    }

    void OptimizeStart(const std::string& png) {
        namespace Conv = CustomTex::Convert;
        const auto place = PlaceOf();
        if (optimize_converter || !place || OptimizeHolds(png)) {
            return;
        }
        optimize_png = png;
        optimize_place = *place;
        optimize_key = cur.key;
        optimize_stopping = false;
        optimize_output.clear();
        optimize_states.erase(png);
        optimize_progress = {Menu::OptimizeState::Converting};
        const int jobs = OptimizeJobs();
        optimize_jobs = jobs;
        VR_LOG_INFO("mods: optimize: converting %s (%d jobs)", png.c_str(), jobs);

        Conv::Request request = Optimize::RequestFor(cur.console, png);
        request.jobs = jobs;
        request.max_jobs = Conv::JobsFor(Conv::UsableCpus(), false, false);
        const std::shared_ptr<OptimizeMail> mail = optimize_mail;
        auto converter = std::make_shared<Conv::Converter>(request, [mail](const Conv::Progress& p) {
            std::lock_guard lock{mail->mutex};
            mail->progress = p; // this thread takes the newest every 250 ms (Polling)
        });
        optimize_converter = converter;
        {
            std::lock_guard lock{mail->mutex};
            mail->running = converter;
            mail->finished = false;
        }
        static std::once_flag quit_hook;
        std::call_once(quit_hook, [] { std::atexit([] { OptimizeQuit(); }); });
        if (optimize_thread.joinable()) {
            optimize_thread.join(); // the last run's, already finished
        }
        optimize_thread = std::thread([this, mail, converter] {
            Conv::LowerThreadPriority(); // the folders and links it makes too
            Conv::Result result = converter->Run();
            {
                std::lock_guard lock{mail->mutex};
                mail->result = std::move(result);
                mail->running.reset();
                mail->finished = true;
            }
            mail->finished_cv.notify_all();
            Wake();
        });
    }

    /// Azahar's ~FrameMods: quitting mid-run stops the converter (its half-written files go; a KTX
    /// cut off by a kill could look done to the next run) and waits for it. At exit, any thread.
    static void OptimizeQuit();

    void OptimizeStop() {
        if (!optimize_converter || optimize_stopping) {
            return;
        }
        VR_LOG_INFO("mods: optimize: Stop");
        optimize_stopping = true;
        optimize_progress.phase = "Stopping";
        optimize_progress.permille = -1;
        optimize_converter->Stop(); // removes its half-written files and ends with kStopped
    }

    void OptimizeDone(int code, bool stopped) {
        namespace CO = CustomTex::Optimize;
        const std::string png = std::exchange(optimize_png, {});
        optimize_stopping = false;
        optimize_progress = {};
        if (stopped) {
            VR_LOG_INFO("mods: optimize: %s stopped", png.c_str());
            optimize_states[png] = {Menu::OptimizeState::Stopped};
        } else if (code != 0) {
            VR_LOG_WARNING("mods: optimize: %s failed (exit %d): %s", png.c_str(), code, optimize_output.c_str());
            optimize_states[png] = {Menu::OptimizeState::Failed, {}, 0, 0, -1, {}, CO::FailureText(code)};
        } else {
            const std::string copy = Optimize::Canon(CO::OptimizedPath(png));
            VR_LOG_INFO("mods: optimize: %s done: %s", png.c_str(), copy.c_str());
            sizes.clear();
            // Azahar's: the copy goes in its pair's place, or on top when neither is on; other packs stay on
            ForgetParts();
            if (CO::IsOptimized(copy)) {
                ChoosePack(optimize_place, optimize_key, copy);
            }
        }
        if (optimize_key == cur.key) {
            RefreshPacks(); // the copy shows in the list, and the row
        }
    }

    /// Azahar's ChoosePack and ApplyPendingPack in one: the pack of the pair is the game's now.
    void ChoosePack(const Tex::Place& place, const std::string& key, const std::string& path) {
        for (const Tex::Pack& p : PacksAt(place, downloader.GetCatalog())) {
            if (p.id != path && Optimize::Canon(p.path) != path) {
                continue;
            }
            const std::vector<Tex::Pack> before = packs;
            const Tex::Result r = SetPackOn(place, p, true);
            VR_LOG_INFO("mods: optimize: %s uses %s%s", key.c_str(), p.path.c_str(),
                        r.ok ? "" : (" (failed: " + r.error + ")").c_str());
            if (r.ok && key == cur.key) {
                packs_changed++; // PCSX2 looks every texture up again (PsxrModsSink)
                tex_needs_restart = cur.console != "PS2"; // as SelectPack
                RefreshPacks();
                NotePacks(before);
                PublishWanted();
            }
            return;
        }
        VR_LOG_WARNING("mods: optimize: %s is gone; the pack stays as it was", path.c_str());
    }

    void UseOriginal(const std::string& pack_id) {
        namespace CO = CustomTex::Optimize;
        const Tex::Pack* pack = PackById(pack_id);
        const auto place = PlaceOf();
        if (pack == nullptr || !place) {
            return;
        }
        const CO::Pair pair = CO::PairOf(pack->path, PackPng(pack->id));
        if (pair.png.empty() || pair.optimized.empty()) {
            return;
        }
        VR_LOG_INFO("mods: optimize: Use Original (%s)", pair.png.c_str());
        ChoosePack(*place, cur.key, Optimize::Canon(pair.png));
    }

    void RemoveOriginalAsk(const std::string& pack_id) {
        namespace CO = CustomTex::Optimize;
        const Tex::Pack* pack = PackById(pack_id);
        const auto place = PlaceOf();
        if (pack == nullptr || !place || removing) {
            return;
        }
        const CO::Pair pair = CO::PairOf(pack->path, PackPng(pack->id));
        if (pair.png.empty() || pair.optimized.empty()) {
            return;
        }
        const CO::RemoveCheck check = CO::CheckRemoveOriginal(pair.optimized, {place->Library()}, ActiveLink(pair.png));
        if (!check.Ok()) {
            VR_LOG_WARNING("mods: optimize: Remove Original refused for %s: %s", pair.png.c_str(),
                           check.error.c_str());
            TheBus().Toast(check.error);
            return;
        }
        pending_remove = Optimize::Canon(pair.optimized);
        pending_pack.clear();
        pending_delete.clear();
        pending_preload = false;
        pending_optimize.clear();
        // Azahar's FromCatalog reads its own download marker; PSXR's is Tex::kMarker
        const auto marker = Tex::ReadMarker(check.original);
        // PSXR next-optimize: what goes from the drive (Azahar's figure is the original's size; a PCSX2
        // pack's DDS are hard-linked into the copy and stay)
        const uint64_t freed = Optimize::FreedBytes(pair.png, pair.optimized);
        tex_dialog = {Menu::ModsDialogKind::RemoveOriginal,
                      Menu::RemoveOriginalBody(freed ? Menu::SizeText(freed) : std::string{},
                                               marker && !marker->id.empty()),
                      ""};
    }

    void RemoveOriginalDo(const std::string& optimized) {
        const auto place = PlaceOf();
        if (removing || !place) {
            return;
        }
        removing = true;
        const std::vector<std::string> roots = {place->Library()};
        const std::string png = Optimize::Canon(CustomTex::Optimize::PairOf(optimized, false).png);
        const std::string active = ActiveLink(png);
        VR_LOG_INFO("mods: optimize: Remove Original of %s", optimized.c_str());
        const std::shared_ptr<OptimizeMail> mail = optimize_mail;
        std::thread([this, mail, optimized, png, roots, active, key = cur.key] {
            std::string error;
            if (CustomTex::Optimize::RemoveOriginal(optimized, roots, active, &error)) {
                error.clear();
            }
            {
                std::lock_guard lock{mail->mutex};
                mail->removed = OptimizeMail::Removed{optimized, png, key, error};
            }
            Wake();
        }).detach();
    }

    void RemoveOriginalDone(const OptimizeMail::Removed& r) {
        removing = false;
        if (!r.error.empty()) {
            VR_LOG_WARNING("mods: optimize: Remove Original failed: %s", r.error.c_str());
            TheBus().Toast(r.error);
        }
        if (r.key != cur.key) {
            return;
        }
        sizes.clear();
        RefreshPacks();
        ListOffers(); // a catalogue pack shows Download again
        if (r.error.empty() && parts.pack_id == r.png) {
            OpenParts(r.optimized); // the page was the original's: the copy's now
        }
    }

    void PollOptimize() {
        std::optional<OptimizeMail::Estimated> estimated;
        std::optional<CustomTex::Convert::Progress> progress;
        std::optional<CustomTex::Convert::Result> result;
        std::optional<OptimizeMail::Removed> removed;
        {
            std::lock_guard lock{optimize_mail->mutex};
            estimated = std::exchange(optimize_mail->estimated, std::nullopt);
            progress = std::exchange(optimize_mail->progress, std::nullopt);
            result = std::exchange(optimize_mail->result, std::nullopt);
            removed = std::exchange(optimize_mail->removed, std::nullopt);
        }
        if (estimated) {
            OptimizeEstimated(*estimated);
        }
        if (progress && optimize_converter && !optimize_stopping) {
            Menu::PackOptimize& row = optimize_progress;
            if (progress->permille / 100 != row.permille / 100) { // the log: every tenth
                VR_LOG_INFO("mods: optimize: %d of %d textures (%d permille)", progress->done, progress->total,
                            progress->permille);
            }
            row.done = progress->done;
            row.total = progress->total;
            row.permille = progress->permille;
            row.done_bytes = progress->done_bytes; // "3.0 of 6.1 GB · 50%"
            row.total_bytes = progress->total_bytes;
        }
        if (optimize_converter && !result) {
            const int jobs = OptimizeJobs();
            if (jobs != optimize_jobs) {
                VR_LOG_INFO("mods: optimize: %d jobs (%s)", jobs, TheBus().MenuOpen() ? "the menu is open" : "the menu is closed");
                optimize_jobs = jobs;
            }
            optimize_converter->SetJobs(jobs); // Azahar's 500 ms timer
        }
        if (result) {
            optimize_converter.reset();
            for (const auto& [rel, why] : result->kept_as_png) {
                VR_LOG_WARNING("mods: optimize: kept as PNG: %s: %s", rel.c_str(), why.c_str());
            }
            optimize_output = result->message;
            OptimizeDone(result->code, optimize_stopping || result->code == CustomTex::Convert::kStopped);
        }
        if (removed) {
            RemoveOriginalDone(*removed);
        }
    }

    /// Azahar's UpdateOptimizeRow, from what this thread knows (optimize_packs.h OptimizeRow).
    Menu::PackOptimize OptimizeRow() const {
        Optimize::RowInput in;
        in.page = PackById(parts.pack_id);
        if (in.page == nullptr || !OptimizeOffered()) { // PSP: a page of parts alone
            return {};
        }
        in.page_png = PackPng(in.page->id);
        in.packs = packs;
        in.converting = optimize_png;
        in.progress = optimize_progress;
        in.checking = optimize_checking;
        in.states = optimize_states;
        in.active_link = ActiveLink(CustomTex::Optimize::PairOf(in.page->path, in.page_png).png);
        in.size_of = [this](const std::string& path) { return PackSizeText(path); };
        return Optimize::OptimizeRow(in);
    }

    /// Azahar's CheckNudge: "Optimize <Pack> for Frame?" once a pack, for a PNG pack of 1 GB or more
    /// turned on or downloaded; or the pack in use, when it is too large to preload.
    void CheckNudge() {
        namespace CO = CustomTex::Optimize;
        if (!nudge_pack.empty()) {
            return;
        }
        const auto place = PlaceOf();
        if (!OptimizeOffered() || !place) {
            nudge_active = false;
            nudge_candidates.clear();
            return;
        }
        if (nudge_active && !packs.empty()) {
            nudge_active = false;
            for (const Tex::Pack& p : packs) {
                if (!p.active || !PackPng(p.id) || !Optimize::InLibrary(*place, p) ||
                    !CO::PairOf(p.path, true).optimized.empty()) {
                    continue;
                }
                VR_LOG_INFO("mods: optimize: asking about %s (too large to preload)", p.path.c_str());
                nudge_pack = p.id;
                nudge_name = p.name;
                return;
            }
        }
        for (const Tex::Pack& p : packs) {
            if (nudge_candidates.erase(p.id) == 0) {
                continue;
            }
            if (!PackPng(p.id) || !Optimize::InLibrary(*place, p)) {
                continue;
            }
            // PSXR next-optimize: the PNG files' bytes (Azahar's packs are PNG only; a PCSX2 pack's DDS
            // stay as they are)
            const uint64_t bytes = Optimize::PngBytes(p.path);
            // A stale copy (an update): asked about again, it was optimized before
            const bool stale = CO::IsStale(CO::OptimizedPath(p.path));
            if (bytes < CO::kNudgeBytes ||
                (!stale && (CO::AskedBefore(config.data_dir, p.id) || !CO::PairOf(p.path, true).optimized.empty()))) {
                continue;
            }
            CO::MarkAsked(config.data_dir, p.id);
            VR_LOG_INFO("mods: optimize: asking about %s (%llu bytes)", p.path.c_str(),
                        static_cast<unsigned long long>(bytes));
            nudge_pack = p.id;
            nudge_name = p.name;
            return;
        }
    }
#else
    void PollOptimize() {}
    void OpenParts(const std::string&) {}
    void PartClicked(int) {}
    void MovePart(int, int) {}
    void AllParts(bool) {}
    void OptimizeAsk(const std::string&) {}
    void OptimizeStart(const std::string&) {}
    void OptimizeStop() {}
    void LayerChanged(int, int) {}
    void UseOriginal(const std::string&) {}
    void RemoveOriginalAsk(const std::string&) {}
    void RemoveOriginalDo(const std::string&) {}
#endif

    // ---- The model ----
    void Publish() {
        Menu::ModsTabModel m;
        TabCaps caps;
        if (!cur.console.empty()) {
            caps.game = true;
            caps.cheats_download = CheatsDownloadable();
            caps.mods = true;
            // Only with something behind it: a pack for the game in the catalogue, or one installed
            // Packs come as archives: no Textures where this build opens none
            caps.textures = Archive::Available() && PlaceOf().has_value() &&
                            (!packs.empty() || HasPackOffers());
            for (const auto& [id, i] : state.mods) {
                caps.reload |= !i.pending.empty(); // a disc patch: the game starts again from its file
            }
            FillCheats(m.cheats);
            FillMods(m.mods);
            {
                std::unique_lock lock{mutex};
                if (game.key == cur.key && game.console == cur.console) {
                    m.mods.turned_off = NamesOf(turned_off);
                    m.mods.turned_off_serial = turned_off_serial;
                }
            }
            FillTextures(m.textures);
        }
        m.zip = zip; // PSXR next-files: Install from Zip's page (with a game or, for Graphics, without)
        TheBus().Publish(m, caps);
    }

    void FillCheats(Menu::CheatsModel& c) const {
        for (const CheatRef& r : Cheats()) {
            Menu::CheatItem item;
            item.name = r.name;
            item.source = r.verified ? Menu::CheatSource::Developer : Menu::CheatSource::User;
            item.enabled = state.cheats_on.count(r.key) != 0;
            item.category = r.category;
            c.cheats.push_back(std::move(item));
        }
        c.download = cheats_state;
        c.status = cheats_status;
    }

    void FillMods(Menu::ModsListModel& mm) const {
        bool pending_patch = false;
        for (const Catalog::Mod* m : Entries()) {
            if (m->IsCheat()) {
                continue;
            }
            const auto it = state.mods.find(m->id);
            if (it != state.mods.end()) {
                Menu::ModRow row;
                row.id = m->id;
                row.name = m->name;
                row.author = m->author;
                row.url = NoLink(m->author_url);
                row.managed = true;
                row.active = it->second.active;
                row.verified = m->verified;
                row.recommended = m->recommended;
                if (!it->second.failed.empty()) {
                    row.detail = it->second.failed;
                }
                pending_patch |= !it->second.pending.empty();
                mm.loaded.push_back(std::move(row));
            }
            Menu::ModOffer o;
            o.id = m->id;
            o.name = m->name;
            o.author = m->author;
            o.url = NoLink(m->author_url);
            o.recommended = m->recommended;
            o.verified = m->verified;
            o.notes = m->notes;
            o.updated = Tex::UpdatedText(m->updated);
            const std::string why = Unavailable(*m);
            if (it != state.mods.end()) {
                o.state = Menu::OfferState::Installed;
            } else if (installing && installing_id == m->id) {
                o.state = Menu::OfferState::Installing;
                o.note = "Downloading";
            } else if (!why.empty()) {
                o.state = Menu::OfferState::Unavailable;
                o.note = why;
            } else if (install_failed == m->id) {
                o.note = "Install Failed: " + install_error;
                o.error = true;
            }
            mm.available.push_back(std::move(o));
        }
        // ListLoaded's order: on, then off
        std::stable_sort(mm.loaded.begin(), mm.loaded.end(),
                         [](const Menu::ModRow& a, const Menu::ModRow& b) { return a.active > b.active; });
        mm.catalog = catalog_state;
        mm.busy = installing;
        mm.dialog = mods_dialog;
        mm.needs_restart = pending_patch;
    }

    void FillTextures(Menu::TexturesModel& t) const {
#ifdef PSXR_OPTIMIZE_PACKS
        // PSXR next-optimize: Azahar's FillPackRows: one row a pack, a pair one row (the one in
        // use, else the optimized copy); a PNG pack or an optimized copy has its page (Customize)
        const auto place = PlaceOf();
        const bool offered = OptimizeOffered() && place.has_value();
        for (const Optimize::PackRow& r : Optimize::PackRows(packs)) {
            const Tex::Pack& p = packs[r.shown];
            const Tex::Pack* other = r.other ? &packs[*r.other] : nullptr;
            Menu::TexturePackItem item;
            item.id = p.id;
            item.name = p.name;
            item.active = r.on;
            item.can_delete = p.managed;
            for (const Tex::PackInfo& o : offers) {
                if (o.installed && o.folder == p.path) {
                    item.verified = o.verified;
                    item.recommended = o.recommended;
                    item.update = o.update;
                    item.detail = Menu::JoinDetail({o.author, o.size_text}); // no size: no " · "
                } else if (p.optimized && (other ? o.installed && o.folder == other->path
                                                 : !p.catalog_id.empty() && o.id == p.catalog_id)) {
                    // the optimized copy of a catalogue pack (with its original, or alone once that is
                    // removed): its chips, its own size
                    item.verified = o.verified;
                    item.recommended = o.recommended;
                    item.detail = Menu::JoinDetail({o.author, PackSizeText(p.path)});
                }
            }
            item.customize = offered && Optimize::InLibrary(*place, p) && (PackPng(p.id) || p.optimized);
            if (const auto it = pack_parts.find(p.id); it != pack_parts.end()) {
                item.customize |= it->second.count >= 2;
                item.detail = Menu::JoinDetail({item.detail, it->second.on_text});
            }
            t.packs.push_back(std::move(item));
        }
        for (const PackLayers::L::Row& r : layer_rows) {
            t.layers.push_back({r.name, r.detail, r.value, r.up, r.down});
        }
        t.parts = parts;
        t.parts.optimize = OptimizeRow();
        t.nudge_pack = nudge_pack;
        t.nudge_name = nudge_name;
        t.busy = removing;
#else
        for (const Tex::Pack& p : packs) {
            Menu::TexturePackItem item;
            item.id = p.id;
            item.name = p.name;
            item.active = p.active;
            item.can_delete = p.managed;
            for (const Tex::PackInfo& o : offers) {
                if (o.installed && o.folder == p.path) {
                    item.verified = o.verified;
                    item.recommended = o.recommended;
                    item.update = o.update;
                    item.detail = Menu::JoinDetail({o.author, o.size_text});
                }
            }
            t.packs.push_back(std::move(item));
        }
#endif
        t.custom_textures = state.custom_textures == 1 && !textures_off_for_memory;
        t.preload = state.preload == 1;
        t.needs_restart = tex_needs_restart;
        t.downloading = tex_downloading;
        t.dialog = tex_dialog;
        t.shown = tex_shown;
        const Tex::State st = downloader.GetState();
        for (const Tex::PackInfo& p : offers) {
            Menu::PackOffer o;
            o.id = p.id;
            o.name = p.name;
            o.author = p.author;
            o.url = NoLink(p.id);
            o.size_text = p.size_text;
            o.updated = Tex::UpdatedText(p.updated);
            o.recommended = p.recommended;
            o.verified = p.verified;
            o.notes = p.notes;
            if (tex_downloading && st.pack_id == p.id) {
                o.state = Menu::PackOfferState::Downloading;
                o.note = st.text;
                o.percent = st.phase == Tex::State::Phase::Downloading && st.bytes_total > 0
                                ? static_cast<int>(std::min<uint64_t>(st.bytes_done * 100 / st.bytes_total, 100))
                            : st.phase == Tex::State::Phase::Extracting ? st.unpack_percent
                                                                        : -1;
                if (st.phase == Tex::State::Phase::Downloading) {
                    o.note = Menu::ProgressSizeText(st.bytes_done, st.bytes_total);
                }
            } else if (p.installed && !p.update) {
                o.state = Menu::PackOfferState::Installed;
            } else if (p.unsupported) {
                // Azahar's Install Mods says "Unsupported Archive" before anything is downloaded;
                // a pack row has no Unavailable state, so it shows as a failed one at once
                o.state = Menu::PackOfferState::Failed;
                o.note = Archive::kUnsupported;
            } else if (p.id == pack_failed) {
                o.state = Menu::PackOfferState::Failed;
                o.note = pack_error;
            } else if (p.update) {
                o.state = Menu::PackOfferState::Update;
            }
            if ((o.state == Menu::PackOfferState::Download || o.state == Menu::PackOfferState::Update) &&
                p.partial) {
                o.resume = Menu::ResumeText(p.partial_bytes, p.size);
            }
            t.downloads.push_back(std::move(o));
        }
    }

    // ---- PSXR next-files: Azahar's Preload (its memguard, preload_budget.h) ----

    /// The running game's pack as a preload holds it (Azahar's PreloadEstimate): each image's
    /// FileCost, a PNG decoded to RGBA8 by its header, a compressed file as it is on disk. The
    /// folder the core reads (Place::Load), the dump folders left out. nullopt: no pack there.
    std::optional<uint64_t> PackEstimate() {
        const auto place = PlaceOf();
        if (!place) {
            return std::nullopt;
        }
        const std::string key = place->Load() + "#" + std::to_string(packs_changed);
        if (key == estimate_key) {
            return estimate;
        }
        estimate_key = key;
        estimate.reset();
        std::error_code ec;
        uint64_t total = 0;
        size_t files = 0;
        const auto opts = fs::directory_options::follow_directory_symlink |
                          fs::directory_options::skip_permission_denied;
        // One pack, or every pack that is on: a texture two of them have is held once, the higher one's
        PsxrTextureParts::Packs several = PsxrTextureParts::Packs::Read(place->Load());
        const bool one = several.Empty();
        if (one) {
            several.All().push_back({place->Load(), PsxrTextureParts::List::Read(place->Load())});
        }
        std::map<uint64_t, std::pair<std::size_t, uint64_t>> held; // by name: its place, its cost
        for (PsxrTextureParts::Packs::Pack& pack : several.All()) {
            if (cur.console == "PSP") {
                pack.parts.IgnoreCase();
            }
            ec.clear();
            fs::recursive_directory_iterator it(pack.dir, opts, ec);
            for (const fs::recursive_directory_iterator end; !ec && it != end; it.increment(ec)) {
                const fs::path& p = it->path();
                if (it->is_directory(ec)) {
                    const std::string name = Lower(p.filename().string());
                    if (name == "dumps" || name == "dump" || name == "new") {
                        it.disable_recursion_pending();
                    }
                    continue;
                }
                const std::string ext = Lower(p.extension().string());
                const bool decoded = ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" ||
                                     ext == ".bmp" || ext == ".tga";
                const bool packed = ext == ".dds" || ext == ".ktx" || ext == ".ktx2" || ext == ".astc" ||
                                    ext == ".zim";
                if (!decoded && !packed) {
                    continue;
                }
                const std::optional<std::size_t> rank = pack.parts.Rank(p.lexically_relative(pack.dir).generic_string());
                if (!rank) {
                    continue; // its part is off
                }
                std::error_code size_ec;
                const uint64_t size = it->file_size(size_ec);
                if (size_ec) {
                    continue;
                }
                uint32_t width = 0, height = 0;
                if (ext == ".png") {
                    std::ifstream f(p, std::ios::binary);
                    uint8_t head[24] = {};
                    if (f.read(reinterpret_cast<char*>(head), sizeof(head))) {
                        PreloadBudget::ParsePngSize(head, width, height);
                    }
                }
                const uint64_t cost = PreloadBudget::FileCost(decoded, size, width, height);
#ifdef PSXR_OPTIMIZE_PACKS
                if (const uint64_t name = one ? 0 : PackParts::NameHash(p.filename().string())) {
                    const auto [known, first] = held.try_emplace(name, *rank, cost);
                    if (!first) {
                        if (*rank < known->second.first) {
                            total = total - known->second.second + cost;
                            known->second = {*rank, cost};
                        }
                        continue;
                    }
                }
#endif
                total += cost;
                ++files;
            }
        }
        if (files > 0) {
            estimate = total;
        }
        VR_LOG_INFO("mods: preload estimate: %zu files, %s in %s", files,
                    PreloadBudget::GbText(static_cast<int64_t>(total)).c_str(), place->Load().c_str());
        return estimate;
    }

    /// Azahar's ShouldPreload with this moment's room (nullopt: no pack). No: "Texture Pack Too Large
    /// to Preload", once for the pack (the core then loads as needed).
    std::optional<bool> PreloadFits() {
        namespace PB = PreloadBudget;
        const auto need = PackEstimate();
        if (!need) {
            preload_refused.clear();
            return std::nullopt; // no pack: nothing to hold
        }
        if (verdict_key == estimate_key) {
            return verdict;
        }
        verdict_key = estimate_key;
        const PB::Room room = PB::ReadRoom();
        const uint64_t reserve = PB::ReserveFromEnv();
        verdict = PB::ShouldPreload(*need, room, reserve);
        if (verdict) {
            preload_refused.clear();
            return true;
        }
        if (preload_refused != estimate_key) {
            preload_refused = estimate_key;
            VR_LOG_INFO("mods: preload refused: the pack %s, the budget %s",
                        PB::GbText(static_cast<int64_t>(*need)).c_str(),
                        PB::GbText(PB::Budget(room, reserve)).c_str());
            TheBus().Toast(PB::kTooLargeToast);
        }
        return false;
    }

    /// Turning Preload on asks first, with the numbers (Azahar's AskPreload).
    void AskPreload() {
        if (tex_dialog.kind != Menu::ModsDialogKind::None) {
            return; // another question is open
        }
        namespace PB = PreloadBudget;
        const PB::ConfirmText t =
            PB::MakeConfirmText(PB::Summarize(PackEstimate(), PB::ReadRoom(), PB::ReserveFromEnv()));
        pending_pack.clear();
        pending_delete.clear();
        pending_preload = true;
        tex_dialog = {Menu::ModsDialogKind::Preload, t.body, t.status_text};
        tex_dialog.rows = t.rows;
        tex_dialog.status = static_cast<int>(t.status);
        tex_dialog.title = t.title;
        if (t.status == PB::Status::TooLarge) { // PSXR next-optimize: Azahar's integ3
            NudgeOptimizeActive();
        }
        std::string rows;
        for (const auto& [label, value] : t.rows) {
            rows += (rows.empty() ? "" : ", ") + label + " " + value;
        }
        VR_LOG_INFO("mods: %s %s; %s", t.title.c_str(), rows.c_str(), t.status_text.c_str());
    }

    void SetPreload(bool on) {
        state.preload = on ? 1 : 0;
        verdict_key.clear();
        SaveState(state_path, state);
        VR_LOG_INFO("mods: Preload %s", on ? "on" : "off");
        PublishWanted();
    }

    // ---- What reaches the game ----
    void PublishWanted() {
        Wanted w;
        w.console = cur.console;
        w.key = cur.key;
        if (!cur.console.empty()) {
            for (const CheatRef& c : Cheats()) {
                if (state.cheats_on.count(c.key)) {
                    w.codes.push_back({c.name, c.code});
                }
            }
            const std::string emu = EmulatorOf(cur.console);
            for (const Catalog::Mod* m : Entries()) {
                const auto it = state.mods.find(m->id);
                if (m->IsCheat() || it == state.mods.end() || !it->second.active) {
                    continue;
                }
                if (CodeKindFits(m->kind, cur.console)) {
                    w.codes.push_back({m->name, JoinLines(m->lines)});
                } else if (m->kind == Catalog::Kind::Settings) {
                    for (const auto& s : m->settings) {
                        if (s.emulator == emu) {
                            w.settings.push_back(s);
                        }
                    }
                }
            }
            w.custom_textures = textures_off_for_memory ? 0 : state.custom_textures;
            w.textures_off_for_memory = textures_off_for_memory;
            w.packs = packs_changed;
            // PSXR next-files: Azahar's Preload, only while the pack fits now (preload_budget.h)
            // (no pack in use: left as it is, so a switch of packs doesn't turn it on in between)
            if (state.preload == 1) {
                const std::optional<bool> fits = PreloadFits();
                w.preload = !fits ? -1 : *fits ? 1 : 0;
            } else if (state.preload == 0) {
                w.preload = 0;
            }
        }
        std::function<void(const Wanted&)> sink;
        {
            std::unique_lock lock{wanted_mutex};
            const uint64_t gen = wanted.generation;
            const bool same = w.console == wanted.console && w.key == wanted.key &&
                              w.codes == wanted.codes && w.custom_textures == wanted.custom_textures &&
                              w.textures_off_for_memory == wanted.textures_off_for_memory &&
                              w.packs == wanted.packs && w.preload == wanted.preload &&
                              w.settings.size() == wanted.settings.size() &&
                              std::equal(w.settings.begin(), w.settings.end(), wanted.settings.begin(),
                                         [](const Catalog::Setting& a, const Catalog::Setting& b) {
                                             return a.emulator == b.emulator && a.section == b.section &&
                                                    a.key == b.key && a.value == b.value;
                                         });
            if (same) {
                return;
            }
            w.generation = gen + 1;
            wanted = w;
            wanted_generation = w.generation;
            if (w.console == "PS2") {
                sink = ps2_sink;
            }
        }
        VR_LOG_INFO("mods: wanted %llu: %zu codes, %zu settings for %s",
                    static_cast<unsigned long long>(w.generation), w.codes.size(), w.settings.size(),
                    w.key.c_str());
        if (sink) {
            sink(w);
        }
    }

    // Guarded by `mutex`
    std::mutex mutex;
    std::condition_variable cv;
    bool woken = false;
    Config config;
    Game game;
    uint64_t game_serial = 0;
    /// What the crash guard turned off for `game`, and the notices so far (Azahar's Serial: the
    /// menu shows the Mods tab once for each)
    std::vector<CrashWatch::Item> turned_off;
    int turned_off_serial = 0;
    std::function<void(const std::string&)> turned_off_hook;
    std::thread thread;
    /// PSXR next-memory: Azahar's custom_textures_off_for_memory (TexturesOffForMemory): off for
    /// the running game, not saved; StartGame takes it back, so does Custom Textures set again.
    std::atomic<bool> textures_off_for_memory{false};
    std::atomic<bool> textures_off_new{false};
    CrashWatch crash; ///< any thread (its own lock, taken after `mutex`)
    std::atomic<bool> pack_turned_off{false};

    // The thread's own
    // PSXR next-files: Install from Zip
    enum class ZipQuestion { None, ReplacePack };
    Menu::ZipModel zip;
    std::string zip_folder; ///< the last folder listed, where the next opens
    bool zip_per_game = false;
    ZipQuestion zip_question = ZipQuestion::None;
    std::string zip_pending; ///< the archive the Replace question is for
    bool lossless_importing = false;
    std::string lossless_file;
    uint64_t seen_serial = 0;
    Game cur;
    std::string cur_serial;
    GameState state;
    std::string state_path;
    Catalog::Mods mods_catalog;
    Menu::CatalogState catalog_state = Menu::CatalogState::Idle;
    Menu::DownloadState cheats_state = Menu::DownloadState::Idle;
    std::string cheats_status;
    std::atomic_bool installing{false};
    std::string installing_id;
    std::atomic_bool install_cancel{false};
    std::string install_failed, install_error;
    Menu::ModsDialog mods_dialog;
    Tex::Downloader downloader;
    std::vector<Tex::Pack> packs;
    std::vector<Tex::PackInfo> offers;
    bool tex_downloading = false;
    bool tex_shown = false;
    bool tex_needs_restart = false;
    // PSXR next-files: Azahar's Preload: its question is open; the pack's estimate (Place::Load and
    // packs_changed it was worked out for); the estimate a toast refused last
    bool pending_preload = false;
    std::string estimate_key;
    std::optional<uint64_t> estimate;
    std::string preload_refused;
    // The verdict for a pack, once for each start of the game, pack and Preload turned on: Azahar
    // decides when the preload starts, and a pack that preloaded is in use, not room, afterwards
    std::string verdict_key;
    bool verdict = true;
    std::atomic_bool restarted{false};
    uint64_t packs_changed = 0;
    std::string pack_failed, pack_error;
    std::string pending_pack, pending_delete;
    Menu::ModsDialog tex_dialog;
    // PSXR next-optimize: Optimize for Frame (Azahar's FrameMods optimize_* and nudge members)
    Menu::TexturePartsModel parts; ///< the pack's page (its Optimize row is made as it is published)
    std::string pending_optimize, pending_remove; ///< the Optimize and Remove Original questions'
    std::string nudge_pack, nudge_name;
    std::set<std::string> nudge_candidates; ///< packs turned on or downloaded, by id
    bool nudge_active = false;              ///< too large to preload: ask about the pack in use
    std::map<std::string, bool> pack_png;   ///< by pack id: it has a PNG (RefreshPacks)
    mutable std::map<std::string, uint64_t> sizes; ///< folders' sizes, by canonical path
#ifdef PSXR_OPTIMIZE_PACKS
    /// Azahar's PartInfo and the open page's parts (FrameMods)
    struct PartsInfo {
        std::size_t count = 0;
        std::string on_text; ///< "6 of 7 Parts"
    };
    std::map<std::string, PartsInfo> pack_parts; ///< by pack id
    PackLayers::L::Game layers;                  ///< the game's packs and their list (RefreshPacks)
    std::vector<PackLayers::L::Row> layer_rows;  ///< Enabled Textures, with two or more packs on
    struct PartAction {
        enum class Kind { None, Part, Folder, Choose } kind = Kind::None;
        std::size_t group = 0;
        std::string key;
    };
    std::vector<PartAction> part_actions; ///< parts.rows'
    CustomTex::Parts::Layout parts_layout;
    CustomTex::Parts::State parts_state;
    std::map<std::string, PackParts::Pack::Preview> part_previews;
    std::shared_ptr<OptimizeMail> optimize_mail = std::make_shared<OptimizeMail>();
    std::shared_ptr<CustomTex::Convert::Converter> optimize_converter;
    std::thread optimize_thread;
    std::string optimize_png, optimize_checking, optimize_output;
    std::string optimize_key; ///< the game it was started for
    Tex::Place optimize_place;
    bool optimize_stopping = false;
    int optimize_jobs = 0;
    Menu::PackOptimize optimize_progress;
    std::map<std::string, Menu::PackOptimize> optimize_states; ///< Stopped, Failed: by PNG pack
    bool removing = false; ///< Remove Original runs (Azahar's textures.busy)
#endif

    // Wanted
    std::mutex wanted_mutex;
    Wanted wanted;
    std::atomic<uint64_t> wanted_generation{0};
    std::function<void(const Wanted&)> ps2_sink;
};

Service& The() {
    static Service* s = new Service; // lives as long as the process (its thread is detached)
    return *s;
}

#ifdef PSXR_OPTIMIZE_PACKS
void Service::OptimizeQuit() {
    const std::shared_ptr<OptimizeMail> mail = The().optimize_mail; // made once, never replaced
    std::shared_ptr<CustomTex::Convert::Converter> running;
    {
        std::lock_guard lock{mail->mutex};
        running = mail->running;
    }
    if (!running) {
        return;
    }
    VR_LOG_INFO("mods: optimize: quitting: the converter stops");
    running->Stop();
    std::unique_lock lock{mail->mutex};
    mail->finished_cv.wait_for(lock, std::chrono::seconds(10), [&] { return mail->finished; });
}
#endif

// ---- Peeks (tests) ----
struct Peek {
    uint32_t addr = 0;
    int bytes = 4;
    bool seen = false;
    uint32_t last = 0;
};

std::vector<Peek>& Peeks() {
    static std::vector<Peek> peeks = [] {
        std::vector<Peek> out;
        std::string spec = Env("PSXR_MODS_PEEK");
        std::size_t i = 0;
        while (i < spec.size()) {
            const std::size_t comma = spec.find(',', i);
            const std::string one = spec.substr(i, comma == std::string::npos ? std::string::npos : comma - i);
            i = comma == std::string::npos ? spec.size() : comma + 1;
            Peek p;
            const std::size_t colon = one.find(':');
            p.addr = static_cast<uint32_t>(std::strtoul(one.substr(0, colon).c_str(), nullptr, 16));
            if (colon != std::string::npos) {
                p.bytes = std::atoi(one.c_str() + colon + 1);
            }
            if (p.bytes == 1 || p.bytes == 2 || p.bytes == 4) {
                out.push_back(p);
            }
        }
        return out;
    }();
    return peeks;
}

// ---- The libretro sink ----
struct LibretroSeen {
    const Libretro::LibretroCore* core = nullptr;
    uint64_t generation = 0;
    unsigned codes = 0;
    std::string ini;
    int textures = -1;
    bool packs_seen = false;
    uint64_t packs = 0;
    bool reload_back_on = false; ///< PS1: replacements were off for a frame; on again now
    unsigned resets = 0;
    bool no_codes = false; ///< PSXR achievements: Hardcore Mode
};
LibretroSeen g_libretro;

} // namespace

void Configure(const Config& config) {
    VR_LOG_INFO("mods: data in %s; catalogue %s", config.data_dir.c_str(),
                Env("PSXR_MODS_CATALOG").empty() ? "from GitHub" : Env("PSXR_MODS_CATALOG").c_str());
    The().Configure(config);
}

void TexturesOffForMemory() {
    The().TexturesOffForMemory();
}

void GameFailed() {
    The().GameFailed();
}

void GameFrame() {
    The().GameFrame();
}

void SetTurnedOffHook(std::function<void(const std::string&)> hook) {
    The().SetTurnedOffHook(std::move(hook));
}

void SetGame(const Game& game) {
    The().SetGame(game);
}

Game CurrentGame() {
    return The().Current();
}

Wanted GetWanted() {
    return The().GetWanted();
}

uint64_t WantedGeneration() {
    return The().Generation();
}

void SetPs2Sink(std::function<void(const Wanted&)> sink) {
    The().SetPs2Sink(std::move(sink));
}

void LibretroBeforeFrame(Libretro::LibretroCore& core, bool no_codes) {
    The().GameFrame();
    const uint64_t gen = The().Generation();
    if (&core != g_libretro.core) {
        g_libretro = {};
        g_libretro.core = &core;
        g_libretro.generation = ~0ull;
        g_libretro.resets = core.Resets();
    }
    if (core.Resets() != g_libretro.resets) {
        g_libretro.resets = core.Resets();
        The().Restarted(); // the game started again: the snackbar's change is in
    }
    if (no_codes != g_libretro.no_codes) {
        g_libretro.no_codes = no_codes;
        g_libretro.generation = ~0ull; // PSXR achievements: the codes go, or come back
    }
    if ((gen != g_libretro.generation && gen != 0) || g_libretro.reload_back_on) {
        const bool new_wanted = gen != g_libretro.generation;
        g_libretro.generation = gen;
        Wanted w = The().GetWanted();
        if (no_codes) {
            w.codes.clear();
        }
        if (w.console == "PS1" || w.console == "PSP") {
            if (new_wanted && (g_libretro.codes > 0 || !w.codes.empty())) {
                const bool reset = core.ResetCheats();
                VR_LOG_INFO("mods: core cheats reset (%u before, %zu now): %s", g_libretro.codes,
                            w.codes.size(), reset ? "done" : "the core has no cheats");
                unsigned index = 0;
                for (const Code& c : w.codes) {
                    const bool ok = core.SetCheat(index++, true, c.text);
                    VR_LOG_INFO("mods: core cheat %u \"%s\": %s", index - 1, c.name.c_str(),
                                ok ? "set" : "the core has no cheats");
                }
                g_libretro.codes = index;
            }
            if (w.console == "PS1") {
                std::string ini;
                for (const Catalog::Setting& s : w.settings) {
                    ini += (ini.empty() ? "" : ";") + s.section + "/" + s.key + "=" + s.value;
                }
                const auto with_textures = [&ini](bool on) {
                    return ini + (ini.empty() ? "" : ";") +
                           "TextureReplacements/EnableVRAMWriteReplacements=" + (on ? "true" : "false");
                };
                // A pack switched or deleted: DuckStation reads the game's texture folder again
                // only when replacements are switched (TextureReplacements::Reload), so they go
                // off for one frame (it lets go of every image) and on again (it reads the folder)
                const bool repack = new_wanted && g_libretro.packs_seen && w.packs != g_libretro.packs &&
                                    w.custom_textures == 1;
                if (new_wanted) {
                    g_libretro.packs = w.packs;
                    g_libretro.packs_seen = true;
                }
                if (w.custom_textures >= 0) {
                    ini = with_textures(w.custom_textures != 0);
                }
                // PSXR next-files: Azahar's Preload, DuckStation's Preload Textures (read with the
                // replacements: at the start, and when they're switched)
                if (w.preload >= 0) {
                    ini += std::string(ini.empty() ? "" : ";") +
                           "TextureReplacements/PreloadTextures=" + (w.preload != 0 ? "true" : "false");
                }
                g_libretro.reload_back_on = false;
                if (repack) {
                    const std::string off = with_textures(false);
                    g_libretro.ini = off;
                    g_libretro.reload_back_on = true;
                    const bool ok = core.SetOption("psxr_ps1_ini", off);
                    VR_LOG_INFO("mods: psxr_ps1_ini \"%s\" for a frame (the pack folder changed): %s",
                                off.c_str(), ok ? "set" : "no such option");
                } else if (ini != g_libretro.ini) {
                    g_libretro.ini = ini;
                    const bool ok = core.SetOption("psxr_ps1_ini", ini);
                    VR_LOG_INFO("mods: psxr_ps1_ini \"%s\": %s", ini.c_str(), ok ? "set" : "no such option");
                }
            } else if (new_wanted && w.custom_textures >= 0 && w.custom_textures != g_libretro.textures) {
                g_libretro.textures = w.custom_textures;
                const bool ok = core.SetOption("ppsspp_texture_replacement",
                                               w.custom_textures ? "enabled" : "disabled");
                VR_LOG_INFO("mods: ppsspp_texture_replacement %s: %s",
                            w.custom_textures ? "enabled" : "disabled", ok ? "set" : "no such option");
            }
        }
    }
    if (!Peeks().empty() && core.Frames() % 60 == 0) {
        size_t size = 0;
        const uint8_t* ram = core.SystemRam(&size);
        PeekLog([ram, size](uint32_t addr, int bytes, uint32_t* value) {
            const uint32_t off = addr & 0x1FFFFFFu; // PS1 0x80xxxxxx, PSP 0x08xxxxxx: from RAM's start
            const uint32_t base = (addr & 0xF0000000u) == 0x80000000u ? off : (addr - 0x08000000u);
            if (!ram || base + static_cast<uint32_t>(bytes) > size) {
                return false;
            }
            uint32_t v = 0;
            for (int i = 0; i < bytes; i++) {
                v |= static_cast<uint32_t>(ram[base + static_cast<uint32_t>(i)]) << (8 * i);
            }
            *value = v;
            return true;
        });
    }
}

void PeekLog(const std::function<bool(uint32_t addr, int bytes, uint32_t* value)>& read) {
    for (Peek& p : Peeks()) {
        uint32_t v = 0;
        if (!read(p.addr, p.bytes, &v)) {
            continue;
        }
        if (!p.seen || v != p.last) {
            VR_LOG_INFO("mods: peek %08X = %0*X", p.addr, p.bytes * 2, v);
            p.seen = true;
            p.last = v;
        }
    }
}

} // namespace PSXR::VR::Mods
