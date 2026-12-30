// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shell/game_scan.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>

#include "vr/settings_keys.h"

namespace PSXR::VR::Games {

namespace fs = std::filesystem;
using Common::GameSystem;

namespace {

std::string Lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string ExtensionOf(const fs::path& p) {
    std::string e = Lower(p.extension().string());
    return e.empty() ? e : e.substr(1);
}

bool Listed(const std::string& ext) {
    static const std::set<std::string> kTypes = {"iso", "bin", "img", "cue", "chd", "cso",
                                                 "zso", "pbp", "elf", "m3u"};
    return kTypes.count(ext) != 0;
}

/// A folder's name that says the console ("psx", "PS2 games", "PSP").
std::optional<GameSystem> FolderHint(const fs::path& file) {
    for (fs::path dir = file.parent_path(); !dir.empty() && dir != dir.root_path();
         dir = dir.parent_path()) {
        const std::string n = Lower(dir.filename().string());
        const auto word = [&](const char* w) {
            const size_t at = n.find(w);
            if (at == std::string::npos) {
                return false;
            }
            const size_t end = at + std::strlen(w);
            const auto edge = [&](size_t i) { return !std::isalnum(static_cast<unsigned char>(n[i])); };
            return (at == 0 || edge(at - 1)) && (end == n.size() || edge(end));
        };
        if (word("psp")) {
            return GameSystem::PSP;
        }
        if (word("ps2") || word("playstation 2") || word("playstation2")) {
            return GameSystem::PS2;
        }
        if (word("psx") || word("ps1") || word("psone") || word("playstation")) {
            return GameSystem::PS1;
        }
    }
    return std::nullopt;
}

std::atomic<ChdReader> s_chd_reader{nullptr};

std::optional<GameSystem> SystemOfDisc(DiscSystem system) {
    switch (system) {
    case DiscSystem::PS1:
        return GameSystem::PS1;
    case DiscSystem::PS2:
        return GameSystem::PS2;
    case DiscSystem::PSP:
        return GameSystem::PSP;
    case DiscSystem::Unknown:
        break;
    }
    return std::nullopt;
}

/// The .bin files a .cue names.
void CueFiles(const fs::path& cue, std::set<std::string>* out) {
    std::ifstream f(cue);
    std::string line;
    while (std::getline(f, line)) {
        const size_t q1 = line.find('"');
        const size_t q2 = q1 == std::string::npos ? std::string::npos : line.find('"', q1 + 1);
        if (q2 != std::string::npos && Lower(line).find("file") != std::string::npos) {
            out->insert(NormalPath((cue.parent_path() / line.substr(q1 + 1, q2 - q1 - 1)).string()));
        }
    }
}

void ScanDir(const fs::path& dir, bool recursive, int depth, std::set<std::string>* seen,
             std::vector<Found>* out) {
    std::error_code ec;
    std::vector<fs::path> files, dirs;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        const fs::path p = it->path();
        const std::string name = p.filename().string();
        if (name.empty() || name[0] == '.') {
            continue; // hidden: .PSX_CHD (an .m3u's discs), .stversions
        }
        std::error_code e2;
        if (it->is_directory(e2)) {
            dirs.push_back(p);
        } else if (Listed(ExtensionOf(p))) {
            files.push_back(p);
        }
    }
    std::sort(files.begin(), files.end());
    std::set<std::string> in_cue;
    for (const fs::path& p : files) {
        if (ExtensionOf(p) == "cue") {
            CueFiles(p, &in_cue);
        }
    }
    for (const fs::path& p : files) {
        const std::string path = NormalPath(p.string());
        const std::string ext = ExtensionOf(p);
        if (in_cue.count(path) || !seen->insert(path).second) {
            continue;
        }
        const DiscId disc = ReadDiscId(path);
        if ((ext == "bin" || ext == "img" || ext == "iso") && disc.system == DiscSystem::Unknown) {
            continue; // no disc in it (a BIOS dump)
        }
        if (SystemOf(path, disc)) {
            out->push_back(EntryFor(path, disc));
        }
    }
    if (recursive && depth < 8) {
        std::sort(dirs.begin(), dirs.end());
        for (const fs::path& d : dirs) {
            ScanDir(d, true, depth + 1, seen, out);
        }
    }
}

} // namespace

std::string NormalPath(const std::string& path) {
    return fs::path(path).lexically_normal().string();
}

std::vector<std::string> SplitFolders(const std::string& value) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= value.size()) {
        const size_t end = value.find_first_of("\n;", pos);
        std::string f = value.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        while (!f.empty() && (f.back() == '\r' || f.back() == ' ')) {
            f.pop_back();
        }
        if (!f.empty()) {
            out.push_back(f);
        }
        if (end == std::string::npos) {
            break;
        }
        pos = end + 1;
    }
    return out;
}

void SetChdReader(ChdReader reader) {
    s_chd_reader = reader;
}

std::optional<GameSystem> SystemOf(const std::string& path, const DiscId& disc) {
    if (const auto system = SystemOfDisc(disc.system)) {
        return system;
    }
    const auto hint = FolderHint(fs::path(path));
    if (disc.chd_known && (!hint || disc.chd_cd != (*hint == GameSystem::PS1))) {
        // Only the console: the serial isn't this game's key (its settings and states go by the file's name).
        std::string why;
        const ChdReader open = s_chd_reader;
        const std::unique_ptr<DiscSectors> sectors = open ? open(DiscFileOf(path), &why) : nullptr;
        if (const auto system =
                sectors ? SystemOfDisc(ReadDiscIdFrom(*sectors).system) : std::nullopt) {
            return system;
        }
    }
    if (hint) {
        return hint;
    }
    const std::string ext = ExtensionOf(fs::path(path));
    if (ext == "chd" && disc.chd_known) {
        return disc.chd_cd ? GameSystem::PS1 : GameSystem::PS2;
    }
    if (ext == "cue" || ext == "bin" || ext == "img" || ext == "m3u" || ext == "pbp") {
        return GameSystem::PS1;
    }
    if (ext == "iso" || ext == "elf") {
        return GameSystem::PS2;
    }
    if (ext == "cso" || ext == "zso") {
        return GameSystem::PSP;
    }
    return std::nullopt;
}

std::optional<GameSystem> ConsoleOfFolder(const std::string& folder) {
    return FolderHint(fs::path(folder) / "game");
}

Found EntryFor(const std::string& path, const DiscId& disc) {
    Found e;
    e.path = NormalPath(path);
    e.file_name = FileStem(path);
    e.title = e.file_name;
    // "Title (USA) (Disc 1)": the title before the first group, the region is the first group.
    if (const size_t open = e.file_name.find(" ("); open != std::string::npos && open > 0) {
        e.title = e.file_name.substr(0, open);
        const size_t close = e.file_name.find(')', open);
        if (close != std::string::npos) {
            e.region = e.file_name.substr(open + 2, close - open - 2);
        }
    }
    e.game_id = disc.serial;
    e.system = SystemOf(path, disc).value_or(GameSystem::PS2);
    return e;
}

std::vector<Found> ScanFolders(const std::vector<std::string>& folders,
                               const std::vector<std::string>& recursive) {
    std::vector<Found> out;
    std::set<std::string> seen;
    for (const std::string& f : recursive) {
        ScanDir(fs::path(f), true, 0, &seen, &out);
    }
    for (const std::string& f : folders) {
        ScanDir(fs::path(f), false, 0, &seen, &out);
    }
    return out;
}

// ---- GameLibrary ---------------------------------------------------------------------------

GameLibrary::GameLibrary(SettingsStore& store_, Publish publish_)
    : store{store_}, publish{std::move(publish_)} {}

GameLibrary::~GameLibrary() {
    for (int id : subscription) {
        if (id) {
            store.Unsubscribe(id);
        }
    }
    {
        std::scoped_lock lock{mutex};
        quit = true;
        cv.notify_all();
    }
    if (thread.joinable()) {
        thread.join();
    }
}

void GameLibrary::Start() {
    subscription[0] = store.Subscribe(Keys::kGameFolders, [this](auto&, auto&) { Rescan(); });
    subscription[1] =
        store.Subscribe(Keys::kGameFoldersRecursive, [this](auto&, auto&) { Rescan(); });
    thread = std::thread([this] { Worker(); });
    Rescan();
}

void GameLibrary::Rescan() {
    std::scoped_lock lock{mutex};
    wanted = true;
    cv.notify_all();
}

void GameLibrary::WaitIdle() {
    std::unique_lock lock{mutex};
    cv.wait(lock, [&] { return quit || (!wanted && !busy); });
}

void GameLibrary::Worker() {
    for (;;) {
        {
            std::unique_lock lock{mutex};
            cv.wait(lock, [&] { return quit || wanted; });
            if (quit) {
                return;
            }
            wanted = false;
            busy = true;
        }
        const std::vector<std::string> folders =
            SplitFolders(store.GetString(Keys::kGameFolders, ""));
        const std::vector<std::string> recursive =
            SplitFolders(store.GetString(Keys::kGameFoldersRecursive, ""));
        const std::vector<Found> found = ScanFolders(folders, recursive);
        auto list = std::make_shared<const FrameXr::Menu::GamesSnapshot>(FrameXr::Menu::MakeSnapshot(
            std::vector<FrameXr::Menu::GameEntry>(found.begin(), found.end()), {}));
        publish(std::move(list));
        {
            std::scoped_lock lock{mutex};
            busy = false;
            cv.notify_all();
        }
    }
}

} // namespace PSXR::VR::Games
