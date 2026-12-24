// SPDX-FileCopyrightText: 2026 AzaharVR contributors, PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Azahar VR's core/frame_covers.cpp (c00087c07); the changes are in frame_covers.h.

#include "vr/covers/frame_covers.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <utility>
#include <cstdio>
#include <filesystem>

#ifdef _WIN32
#include <windows.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#endif

#include "vr/log.h"
#include "vr/mods/http.h"
#include "vr/online/online_http.h"

namespace PSXR::VR::Covers {

namespace FileUtil { // the calls Azahar's frame_covers makes
namespace fs = std::filesystem;
inline bool Exists(const std::string& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}
inline bool Delete(const std::string& p) {
    std::error_code ec;
    return fs::remove(p, ec);
}
inline bool Rename(const std::string& a, const std::string& b) {
    std::error_code ec;
    fs::rename(a, b, ec);
    return !ec;
}
inline bool CreateFullPath(const std::string& file) {
    std::error_code ec;
    fs::create_directories(fs::path(file).parent_path(), ec);
    return !ec || fs::is_directory(fs::path(file).parent_path());
}
inline std::size_t WriteStringToFile(bool, const std::string& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(s.data(), static_cast<std::streamsize>(s.size()));
    return out ? s.size() : 0;
}
} // namespace FileUtil

namespace {

constexpr std::string_view kHost = "https://raw.githubusercontent.com";

/// The repository of a system's covers.
std::string_view RepositoryOf(Common::GameSystem system) {
    switch (system) {
    case Common::GameSystem::PS1: // PSXR
        return "Sony_-_PlayStation";
    case Common::GameSystem::PS2:
        return "Sony_-_PlayStation_2";
    case Common::GameSystem::PSP:
        return "Sony_-_PlayStation_Portable";
    default:
        return {};
    }
}

/// Every byte but letters, digits and -._~ as %XX.
std::string Encoded(std::string_view text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '.' || c == '_' || c == '~') {
            out += ch;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 0xF];
        }
    }
    return out;
}

} // namespace

std::string ThumbnailName(std::string_view name) {
    std::string out(name);
    for (char& c : out) {
        if (std::string_view("&*/:`<>?\\|\"").find(c) != std::string_view::npos) {
            c = '_';
        }
    }
    return out;
}

std::optional<Source> SourceFor(Common::GameSystem system, std::string_view file_stem, Art art) {
    const std::string name = ThumbnailName(file_stem);
    // Every No-Intro name ends with a "(USA)" tag: a name without one cannot match, so it is not
    // sent either (the name list finds those)
    if (!name.ends_with(')') || name.find(" (") == std::string::npos) {
        return std::nullopt;
    }
    return SourceForName(system, name, art);
}

std::optional<Source> SourceForName(Common::GameSystem system, std::string_view name, Art art) {
    const std::string_view repository = RepositoryOf(system);
    if (repository.empty() || name.empty()) {
        return std::nullopt;
    }
    const char* folder = art == Art::Title  ? "Named_Titles"
                         : art == Art::Snap ? "Named_Snaps"
                                            : "Named_Boxarts";
    return Source{std::string(kHost), "/libretro-thumbnails/" + std::string(repository) +
                                          "/master/" + folder + "/" +
                                          Encoded(std::string(name) + ".png")};
}

namespace {

/// A tag's words, lower case: "(USA, Europe)" gives "usa, europe".
std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

/// The title before the first tag.
std::string_view TitleOf(std::string_view name) {
    const auto tag = name.find_first_of("([");
    return tag == std::string_view::npos ? name : name.substr(0, tag);
}

/// The tags after the title, lower case.
std::string TagsOf(std::string_view name) {
    const auto tag = name.find_first_of("([");
    return tag == std::string_view::npos ? std::string{} : Lower(name.substr(tag));
}

constexpr std::array<std::string_view, 7> kOddCopies{"demo",   "beta",  "proto", "kiosk",
                                                     "sample", "debug", "pirate"};
constexpr std::array<std::string_view, 4> kRegions{"usa", "world", "europe", "japan"};

} // namespace

std::string TitleKey(std::string_view name) {
    std::string title = Lower(TitleOf(name));
    // "5400 - Ni no Kuni": a release list's number
    if (title.size() > 7 && std::isdigit(static_cast<unsigned char>(title[0])) &&
        title.find(" - ") != std::string::npos && title.find(" - ") <= 5) {
        title.erase(0, title.find(" - ") + 3);
    }
    // Words of letters and digits; "the" and "and" left out wherever they are ("Wizard of Oz,
    // The", "Wizard of Oz The"; libretro spells & as _)
    std::string out;
    std::string word;
    const auto end_word = [&] {
        if (word != "the" && word != "and") {
            out += word;
        }
        word.clear();
    };
    for (std::size_t i = 0; i < title.size(); i++) {
        const auto c = static_cast<unsigned char>(title[i]);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            word += static_cast<char>(c);
        } else if (c == '\'') {
            // "Luigi's": one word
        } else if (c == 0xC3 && i + 1 < title.size() &&
                   static_cast<unsigned char>(title[i + 1]) >= 0xA8 &&
                   static_cast<unsigned char>(title[i + 1]) <= 0xAB) { // é è ê ë
            word += 'e';
            i++;
        } else {
            end_word();
        }
    }
    end_word();
    return out;
}

bool Askable(Common::GameSystem system, std::string_view file_stem) {
    return !RepositoryOf(system).empty() && TitleKey(file_stem).size() >= 2;
}

std::optional<std::string> BestMatch(const std::vector<std::string>& names,
                                     std::string_view file_stem) {
    const std::string key = TitleKey(file_stem);
    if (key.size() < 2) {
        return std::nullopt;
    }
    const std::string own_tags = TagsOf(file_stem);
    const auto has = [](const std::string& tags, std::string_view word) {
        return tags.find(word) != std::string::npos;
    };
    std::optional<std::string> best;
    int best_score = -1;
    for (const std::string& name : names) {
        if (TitleKey(name) != key) {
            continue;
        }
        const std::string tags = TagsOf(name);
        int score = 0;
        bool odd = false;
        for (const std::string_view word : kOddCopies) {
            odd |= has(tags, word) && !has(own_tags, word);
        }
        if (odd) {
            continue;
        }
        for (std::size_t r = 0; r < kRegions.size(); r++) {
            if (has(tags, kRegions[r])) {
                score += has(own_tags, kRegions[r]) ? 100 : 10 - static_cast<int>(r) * 2;
                break;
            }
        }
        if (!own_tags.empty() && tags == own_tags) {
            score += 1000;
        }
        // the plainer copy: no "(Rev 2)" or "(Virtual Console)" unless the file says so
        score -= static_cast<int>(std::count(tags.begin(), tags.end(), '('));
        if (score > best_score || (score == best_score && best && name < *best)) {
            best_score = score;
            best = name;
        }
    }
    return best;
}

std::vector<std::string> NamesInTree(std::string_view json) {
    std::vector<std::string> out;
    // A list GitHub cut short is no list (it would be kept for kIndexAge)
    for (std::size_t at = json.find("\"truncated\""); at != std::string_view::npos;
         at = json.find("\"truncated\"", at + 1)) {
        const std::size_t value = json.find_first_not_of(" :", at + 11);
        if (value != std::string_view::npos && json.substr(value, 4) == "true") {
            return out;
        }
    }
    static constexpr std::string_view kKey = "\"path\":";
    static constexpr std::string_view kFolder = "Named_Boxarts/";
    for (std::size_t at = json.find(kKey); at != std::string_view::npos;
         at = json.find(kKey, at + 1)) {
        std::size_t q = json.find('"', at + kKey.size());
        if (q == std::string_view::npos) {
            break;
        }
        const std::size_t end = json.find('"', q + 1);
        if (end == std::string_view::npos) {
            break;
        }
        const std::string_view path = json.substr(q + 1, end - q - 1);
        if (path.starts_with(kFolder) && path.ends_with(".png") &&
            path.find('\\') == std::string_view::npos) {
            out.emplace_back(path.substr(kFolder.size(), path.size() - kFolder.size() - 4));
        }
    }
    return out;
}

Image ImageOf(std::string_view bytes) {
    if (bytes.starts_with("\x89PNG\r\n\x1a\n")) {
        return Image::Png;
    }
    if (bytes.starts_with("\xFF\xD8\xFF")) {
        return Image::Jpeg;
    }
    return Image::None;
}

RawReply HttpsGet(const std::string& host, const std::string& path, std::size_t max_bytes,
                  const std::atomic_bool* cancel) {
    Mods::Http::Request request;
    request.url = host + path;
    request.max_bytes = max_bytes;
    request.cancel = cancel;
    // Test runs with made-up servers (Online::SetTestHosts) never leave this machine.
    const int test = Online::TestPort(request.url);
    request.loopback_port = test > 0 ? test : 0;
    const Mods::Http::Reply reply =
        test < 0 ? Mods::Http::Reply{.error = "No connection"} : Mods::Http::Get(request);
    RawReply out;
    out.status = reply.status;
    out.body = reply.body;
    out.error = reply.error;
    VR_LOG_INFO("covers: GET %s: %d %s", request.url.c_str(), reply.status, reply.error.c_str());
    return out;
}

Fetched Fetch(const Get& get, const Source& source) {
    Fetched out;
    if (!source.host.starts_with("https://")) {
        out.why = "not https";
        return out;
    }
    const auto reply = get(source.host, source.path, kMaxBytes);
    if (reply.status == 404) {
        out.result = Fetched::Result::NotThere;
    } else if (!reply.error.empty() || reply.status != 200) {
        out.why = !reply.error.empty() ? reply.error : "status " + std::to_string(reply.status);
        out.stop = (reply.status == 0 && reply.error != "Download too large") ||
                   reply.status == 403 || reply.status == 429;
    } else if (reply.body.size() > kMaxBytes) {
        out.why = "too large";
    } else if (ImageOf(reply.body) == Image::None) {
        // libretro-thumbnails keeps some names as git links, which raw.githubusercontent.com
        // serves as the target's file name: follow one, in the same folder
        const std::string& target = reply.body;
        const auto slash = source.path.rfind('/');
        if (target.size() < 512 && target.ends_with(".png") &&
            target.find_first_of("/\\\n") == std::string::npos && slash != std::string::npos) {
            const auto again = get(source.host,
                                   source.path.substr(0, slash + 1) + Encoded(target), kMaxBytes);
            if (again.status == 200 && again.error.empty() && again.body.size() <= kMaxBytes &&
                ImageOf(again.body) != Image::None) {
                out.result = Fetched::Result::Got;
                out.bytes = again.body;
                return out;
            }
        }
        out.why = "not an image";
    } else {
        out.result = Fetched::Result::Got;
        out.bytes = reply.body;
    }
    return out;
}

bool NetworkUp() {
#ifdef _WIN32
    // wininet's own answer, without linking it
    const HMODULE wininet = LoadLibraryW(L"wininet.dll");
    if (wininet == nullptr) {
        return true;
    }
    using Connected = BOOL(WINAPI*)(LPDWORD, DWORD);
    const auto connected = reinterpret_cast<Connected>(
        reinterpret_cast<void*>(GetProcAddress(wininet, "InternetGetConnectedState")));
    DWORD flags = 0;
    const bool up = connected == nullptr || connected(&flags, 0) != FALSE;
    FreeLibrary(wininet);
    return up;
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) {
        return true;
    }
    bool up = false;
    for (const ifaddrs* i = list; i != nullptr && !up; i = i->ifa_next) {
        if (i->ifa_addr == nullptr || (i->ifa_flags & IFF_LOOPBACK) != 0 ||
            (i->ifa_flags & IFF_RUNNING) == 0) {
            continue;
        }
        if (i->ifa_addr->sa_family == AF_INET) {
            up = true;
        } else if (i->ifa_addr->sa_family == AF_INET6) {
            up = !IN6_IS_ADDR_LINKLOCAL(
                &reinterpret_cast<const sockaddr_in6*>(i->ifa_addr)->sin6_addr);
        }
    }
    freeifaddrs(list);
    return up;
#endif
}

// ---- The covers folder ----

namespace {

constexpr const char* kLibretro = "libretro-thumbnails/";
constexpr const char* kGrid = "steamgriddb/";

/// A system's folder.
const char* FolderOf(Common::GameSystem system) {
    switch (system) {
    case Common::GameSystem::PS1: // PSXR
        return "ps1/";
    case Common::GameSystem::PSP:
        return "psp/";
    default:
        return "ps2/";
    }
}

constexpr std::array<std::pair<Choice, const char*>, 4> kChoiceNames{{
    {Choice::None, "none"},
    {Choice::Own, "own"},
    {Choice::Title, "title"},
    {Choice::Snap, "snap"},
}};

std::string MissingKey(const Game& game, Art art) {
    if (const auto source = SourceFor(game.system, game.stem, art)) {
        return source->path;
    }
    const auto named = SourceForName(game.system, ThumbnailName(game.stem), art);
    return named ? named->path : std::string{};
}

/// A whole file or none: written beside it, then renamed.
bool WriteFile(const std::string& path, const std::string& bytes) {
    const std::string part = path + ".part";
    if (!FileUtil::CreateFullPath(path) ||
        FileUtil::WriteStringToFile(false, part, bytes) != bytes.size()) {
        FileUtil::Delete(part);
        return false;
    }
#ifdef _WIN32
    FileUtil::Delete(path); // it renames over nothing
#endif
    if (!FileUtil::Rename(part, path)) {
        FileUtil::Delete(part);
        return false;
    }
    return true;
}

template <typename Line>
void EachLine(const std::string& path, Line&& line) {
#ifdef _WIN32 // AzaharVR: the name is UTF-8
    std::ifstream in;
    in.open(std::filesystem::path(std::u8string(path.begin(), path.end())));
#else
    std::ifstream in(path);
#endif
    std::string text;
    while (std::getline(in, text)) {
        if (!text.empty()) {
            line(text);
        }
    }
}

} // namespace

std::string Game::Id() const {
    std::uint32_t hash = 2166136261u; // FNV-1a
    for (const char c : stem) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
    }
    char text[48];
    std::snprintf(text, sizeof(text), "%016llx-%08x", static_cast<unsigned long long>(key),
                  static_cast<unsigned>(hash));
    return FolderOf(system) + std::string(text);
}

Library::Library(std::string dir_) : dir{std::move(dir_)} {
    EachLine(dir + "choices.txt", [this](const std::string& line) {
        const std::size_t tab = line.find('\t');
        for (const auto& [choice, name] : kChoiceNames) {
            if (tab != std::string::npos && line.substr(0, tab) == name) {
                choices[line.substr(tab + 1)] = choice;
            }
        }
    });
    EachLine(dir + kLibretro + "missing.txt", [this](const std::string& line) {
        const std::size_t tab = line.find('\t');
        if (tab != std::string::npos) {
            missing[line.substr(tab + 1)] =
                static_cast<std::time_t>(std::strtoll(line.c_str(), nullptr, 10));
        }
    });
    EachLine(dir + kGrid + "missing.txt", [this](const std::string& line) {
        const std::size_t tab = line.find('\t');
        if (tab != std::string::npos) {
            grid_missing[line.substr(tab + 1)] =
                static_cast<std::time_t>(std::strtoll(line.c_str(), nullptr, 10));
        }
    });
    has_known = FileUtil::Exists(dir + "known.txt");
    EachLine(dir + "known.txt", [this](const std::string& line) { known.insert(line); });
}

std::string Library::FileOf(const Game& game, Art art) const {
    const char* name = art == Art::Title ? "-title.png" : art == Art::Snap ? "-snap.png" : "-box.png";
    return dir + kLibretro + game.Id() + name;
}

std::string Library::OwnOf(const Game& game) const {
    return dir + "own/" + game.Id() + ".png";
}

std::string Library::Shown(const Game& game) const {
    if (game.key == 0) {
        return {};
    }
    std::string file;
    switch (ChoiceOf(game)) {
    case Choice::None:
        return {};
    case Choice::Own:
        file = OwnOf(game);
        break;
    case Choice::Title:
        file = FileOf(game, Art::Title);
        break;
    case Choice::Snap:
        file = FileOf(game, Art::Snap);
        break;
    default:
        file = FileOf(game, Art::Box);
        if (!FileUtil::Exists(file)) {
            file = GridOf(game);
        }
        break;
    }
    return FileUtil::Exists(file) ? file : std::string{};
}

Choice Library::ChoiceOf(const Game& game) const {
    std::scoped_lock lock{mutex};
    const auto it = choices.find(game.Id());
    return it != choices.end() ? it->second : Choice::Automatic;
}

void Library::Choose(const Game& game, Choice choice) {
    if (game.key == 0) {
        return;
    }
    std::scoped_lock lock{mutex};
    if (choice == Choice::Automatic) {
        choices.erase(game.Id());
    } else {
        choices[game.Id()] = choice;
    }
    if (choice != Choice::Own) {
        FileUtil::Delete(OwnOf(game));
    }
    SaveChoices();
}

std::string Library::SetOwn(const Game& game, const std::string& bytes) {
    if (bytes.size() > kMaxOwnBytes) {
        return "too large";
    }
    if (game.key == 0 || ImageOf(bytes) == Image::None) {
        return "not an image";
    }
    if (!WriteFile(OwnOf(game), bytes)) {
        return "not written";
    }
    Choose(game, Choice::Own);
    return {};
}

bool Library::Has(const Game& game, Art art) const {
    return game.key != 0 && (FileUtil::Exists(FileOf(game, art)) ||
                             (art == Art::Box && FileUtil::Exists(GridOf(game))));
}

bool Library::Wanted(const Game& game, std::time_t now) const {
    return game.key != 0 && ChoiceOf(game) == Choice::Automatic && !Has(game, Art::Box) &&
           Askable(game.system, game.stem) &&
           (!KnownMissing(game, Art::Box, now) || (use_grid && !GridKnownMissing(game, now)));
}

std::string Library::GridOf(const Game& game) const {
    return dir + kGrid + game.Id() + "-box.png";
}

bool Library::GridKnownMissing(const Game& game, std::time_t now) const {
    std::scoped_lock lock{mutex};
    const auto it = grid_missing.find(game.Id());
    return it != grid_missing.end() && now - it->second < kRetryGrid;
}

bool Library::StoreGrid(const Game& game, const std::string& bytes) {
    return game.key != 0 && WriteFile(GridOf(game), bytes);
}

void Library::MarkGridMissing(const Game& game, std::time_t now) {
    std::scoped_lock lock{mutex};
    grid_missing[game.Id()] = now;
    SaveGridMissing();
}

void Library::ForgetGridMissing() {
    std::scoped_lock lock{mutex};
    if (!grid_missing.empty()) {
        grid_missing.clear();
        SaveGridMissing();
    }
}

void Library::SaveGridMissing() const {
    std::string text;
    for (const auto& [id, when] : grid_missing) {
        text += std::to_string(static_cast<long long>(when)) + '\t' + id + '\n';
    }
    WriteFile(dir + kGrid + "missing.txt", text);
}

bool Library::KnownMissing(const Game& game, Art art, std::time_t now) const {
    std::scoped_lock lock{mutex};
    const auto it = missing.find(MissingKey(game, art));
    return it != missing.end() && now - it->second < kRetryMissing;
}

bool Library::Store(const Game& game, Art art, const std::string& bytes) {
    if (game.key == 0 || !WriteFile(FileOf(game, art), bytes)) {
        return false;
    }
    std::scoped_lock lock{mutex};
    if (missing.erase(MissingKey(game, art)) > 0) {
        SaveMissing();
    }
    return true;
}

std::vector<std::string> Library::Names(const Get& get, Common::GameSystem system,
                                        std::time_t now) {
    {
        std::scoped_lock lock{mutex};
        if (const auto it = names.find(system); it != names.end()) {
            return it->second;
        }
    }
    const std::string_view repository = RepositoryOf(system);
    if (repository.empty()) {
        return {};
    }
    const std::string file = dir + kLibretro + FolderOf(system) + "names.txt";
    std::vector<std::string> list;
    std::time_t when = 0;
    bool first = true;
    EachLine(file, [&](const std::string& line) {
        if (first) {
            when = static_cast<std::time_t>(std::strtoll(line.c_str(), nullptr, 10));
            first = false;
        } else if (!line.empty()) {
            list.push_back(line);
        }
    });
    if (list.empty() || now - when >= kIndexAge) {
        const auto reply = get("https://api.github.com",
                               "/repos/libretro-thumbnails/" + std::string(repository) +
                                   "/git/trees/master?recursive=1",
                               kMaxIndexBytes);
        std::vector<std::string> fresh;
        if (reply.status == 200 && reply.error.empty()) {
            fresh = NamesInTree(reply.body);
        }
        if (!fresh.empty()) {
            list = std::move(fresh);
            std::string text = std::to_string(static_cast<long long>(now)) + '\n';
            for (const std::string& name : list) {
                text += name + '\n';
            }
            WriteFile(file, text);
            VR_LOG_INFO("covers: %zu names of %.*s", list.size(),
                        static_cast<int>(repository.size()), repository.data());
        } else {
            VR_LOG_INFO("covers: no name list of %.*s (%s)", static_cast<int>(repository.size()),
                        repository.data(),
                        (!reply.error.empty() ? reply.error
                                              : "status " + std::to_string(reply.status))
                            .c_str());
        }
    }
    std::scoped_lock lock{mutex};
    names[system] = list;
    return list;
}

void Library::MarkMissing(const Game& game, Art art, std::time_t now) {
    std::scoped_lock lock{mutex};
    missing[MissingKey(game, art)] = now;
    SaveMissing();
}

bool Library::HasKnown() const {
    std::scoped_lock lock{mutex};
    return has_known;
}

bool Library::Known(const Game& game) const {
    std::scoped_lock lock{mutex};
    return known.contains(game.Id());
}

void Library::AddKnown(const std::vector<Game>& games) {
    std::scoped_lock lock{mutex};
    bool changed = !has_known;
    for (const Game& game : games) {
        changed |= known.insert(game.Id()).second;
    }
    has_known = true;
    if (!changed) {
        return;
    }
    std::string text;
    for (const std::string& id : known) {
        text += id + '\n';
    }
    WriteFile(dir + "known.txt", text);
}

void Library::SaveChoices() const {
    std::string text;
    for (const auto& [id, choice] : choices) {
        for (const auto& [c, name] : kChoiceNames) {
            if (c == choice) {
                text += std::string(name) + '\t' + id + '\n';
            }
        }
    }
    WriteFile(dir + "choices.txt", text);
}

void Library::SaveMissing() const {
    std::string text;
    for (const auto& [path, when] : missing) {
        text += std::to_string(static_cast<long long>(when)) + '\t' + path + '\n';
    }
    WriteFile(dir + kLibretro + "missing.txt", text);
}

Outcome Download(const Get& get, Library& library, const Game& game, Art art, std::time_t now,
                 const std::function<bool(const std::string& bytes)>& is_image) {
    if (!Askable(game.system, game.stem) || game.key == 0 ||
        library.KnownMissing(game, art, now)) {
        return Outcome::NotThere; // not asked for
    }
    if (library.Has(game, art)) {
        return Outcome::Got;
    }
    const auto source = SourceFor(game.system, game.stem, art);
    Fetched fetched;
    if (source) {
        fetched = Fetch(get, *source);
    } else {
        fetched.result = Fetched::Result::NotThere;
    }
    // Not under the file's own name (no tags, or other tags than the source's): the source's
    // name list, by title
    if (fetched.result == Fetched::Result::NotThere) {
        const auto match = BestMatch(library.Names(get, game.system, now), game.stem);
        const auto named = match ? SourceForName(game.system, *match, art) : std::nullopt;
        if (named && (!source || named->path != source->path)) {
            VR_LOG_INFO("covers: %s: as %s", game.stem.c_str(), match->c_str());
            fetched = Fetch(get, *named);
        }
    }
    if (fetched.result == Fetched::Result::Failed) {
        VR_LOG_INFO("covers: %s: %s", game.stem.c_str(), fetched.why.c_str());
        return fetched.stop ? Outcome::Stop : Outcome::Failed;
    }
    // A PNG's or JPEG's signature, but no image: as if not there
    if (fetched.result == Fetched::Result::NotThere || !is_image(fetched.bytes)) {
        library.MarkMissing(game, art, now);
        return Outcome::NotThere;
    }
    return library.Store(game, art, fetched.bytes) ? Outcome::Got : Outcome::Failed;
}

// ---- "Download Thumbnails?" ----

void NewGames::Scanned(const std::vector<Listed>& games, Library& library, std::time_t now) {
    const bool only_note = !library.HasKnown() ||
                           std::all_of(games.begin(), games.end(), [](const Listed& g) {
                               return false; // PSXR: every system asks (Azahar: the 3DS games note only)
                           });
    std::vector<Game> seen;
    std::set<std::string> ids;
    waiting.clear(); // the ones still listed are found again
    for (const Listed& g : games) {
        if (library.Known(g.game) || !ids.insert(g.game.Id()).second) {
            continue;
        }
        if (only_note || !library.Wanted(g.game, now)) {
            seen.push_back(g.game);
        } else {
            waiting.push_back(g);
        }
    }
    library.AddKnown(seen);
}

std::vector<NewGames::Listed> NewGames::Take(Library& library, const Now& now) {
    if (waiting.empty() || now.running || (!now.automatic && !now.online)) {
        return {};
    }
    const std::vector<Listed> out = std::exchange(waiting, {});
    std::vector<Game> games;
    for (const Listed& g : out) {
        games.push_back(g.game);
    }
    library.AddKnown(games);
    return now.automatic ? std::vector<Listed>{} : out;
}

} // namespace PSXR::VR::Covers
