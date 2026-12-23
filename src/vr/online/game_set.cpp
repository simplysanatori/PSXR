// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/online/game_set.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>

#include "OnlineLibrary/Common.h"
#include "vr/log.h"
#include "vr/mods/archive.h"

namespace PSXR::VR::Online {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxFiles = 500;

std::string ExtensionOf(const std::string& name) {
    const auto dot = name.rfind('.');
    std::string out = dot == std::string::npos ? std::string{} : name.substr(dot + 1);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string ReadText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string text(256 * 1024, '\0'); // no sheet or playlist is longer
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return text;
}

std::string Line(std::string line) {
    if (line.starts_with("\xEF\xBB\xBF")) {
        line.erase(0, 3);
    }
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos) {
        return {};
    }
    return line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
}

/// The files a .cue names.
std::vector<std::string> CueFiles(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string raw; std::getline(in, raw);) {
        const std::string line = Line(raw);
        std::string head = line.substr(0, 4);
        std::transform(head.begin(), head.end(), head.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (head != "FILE" || line.size() < 6) {
            continue;
        }
        const auto open = line.find('"');
        const auto close = open == std::string::npos ? open : line.find('"', open + 1);
        if (close != std::string::npos) {
            out.push_back(line.substr(open + 1, close - open - 1));
        } else {
            const std::string rest = Line(line.substr(5));
            out.push_back(rest.substr(0, rest.rfind(' ')));
        }
    }
    return out;
}

/// A .m3u's discs.
std::vector<std::string> PlaylistFiles(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string raw; std::getline(in, raw);) {
        const std::string line = Line(raw);
        if (!line.empty() && line.front() != '#') {
            out.push_back(line.substr(0, line.find('|')));
        }
    }
    return out;
}

/// `name`, as a sheet in `from` says it, among the set's files ("" when it is not there or leads
/// out of the set).
std::string Resolve(const std::set<std::string>& files, const std::string& from, std::string name) {
    std::replace(name.begin(), name.end(), '\\', '/');
    if (name.starts_with("./")) {
        name.erase(0, 2);
    }
    if (name.empty() || name.front() == '/' || name.find("..") != std::string::npos ||
        name.find(':') != std::string::npos) {
        return {};
    }
    const std::string path = from.empty() ? name : from + "/" + name;
    return files.contains(path) ? path : std::string{};
}

bool SafePath(const fs::path& relative) {
    return std::all_of(relative.begin(), relative.end(), [](const fs::path& part) {
        return OnlineLibrary::CheckFileName(part.string()).ok();
    });
}

/// The set in `root`: safe names, whole sheets, something to play. Fixes the server's playlist.
bool CheckSet(const fs::path& root, const std::vector<std::string>& listed, bool own_playlists) {
    std::set<std::string> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path relative = it->path().lexically_relative(root);
        if (it->is_symlink(ec) || !SafePath(relative) || files.size() >= kMaxFiles) {
            return false;
        }
        if (it->is_regular_file(ec)) {
            files.insert(relative.generic_string());
        }
    }
    if (ec) {
        return false;
    }
    const auto folder_of = [](const std::string& file) {
        const auto slash = file.rfind('/');
        return slash == std::string::npos ? std::string{} : file.substr(0, slash);
    };
    std::set<std::string> tracks;
    bool playable = false;
    for (const std::string& file : files) {
        playable |= IsPlayableFile(file) || ExtensionOf(file) == "cue";
        if (ExtensionOf(file) != "cue") {
            continue;
        }
        const auto named = CueFiles(ReadText(root / file));
        for (const std::string& name : named) {
            const std::string track = Resolve(files, folder_of(file), name);
            if (track.empty()) {
                return false;
            }
            tracks.insert(track);
        }
        if (named.empty()) {
            return false;
        }
    }
    for (const std::string& file : files) {
        if (ExtensionOf(file) != "m3u") {
            continue;
        }
        const std::string name = fs::path(file).filename().string();
        // The server's own, not one of the player's files
        const bool own = !own_playlists && std::find(listed.begin(), listed.end(), name) == listed.end();
        std::vector<std::string> discs;
        for (const std::string& entry : PlaylistFiles(ReadText(root / file))) {
            const std::string disc = Resolve(files, folder_of(file), entry);
            if (disc.empty()) {
                return false;
            }
            if (!own || (!tracks.contains(disc) && (IsPlayableFile(disc) || ExtensionOf(disc) == "cue"))) {
                discs.push_back(entry);
            }
        }
        if (!own) {
            continue;
        }
        if (discs.size() < 2) {
            fs::remove(root / file, ec); // one disc needs none
            continue;
        }
        std::ofstream out(root / file, std::ios::binary | std::ios::trunc);
        for (const std::string& disc : discs) {
            out << disc << '\n';
        }
        out.close();
        if (!out) {
            return false;
        }
    }
    return playable;
}

/// All of `from`'s files into the folder `to`, none over another: all or none.
SetResult MoveFlat(const fs::path& from, const fs::path& to) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(from, ec)) {
        if (!entry.is_regular_file(ec)) {
            return SetResult::Unusable;
        }
        files.push_back(entry.path());
    }
    for (const fs::path& file : files) {
        if (fs::exists(fs::symlink_status(to / file.filename(), ec))) {
            return SetResult::Exists;
        }
    }
    for (std::size_t i = 0; i < files.size(); i++) {
        fs::rename(files[i], to / files[i].filename(), ec);
        if (ec) {
            while (i-- > 0) {
                fs::rename(to / files[i].filename(), files[i], ec);
            }
            return SetResult::Disk;
        }
    }
    return SetResult::Installed;
}

} // namespace

bool IsPlayableFile(const std::string& file_name) {
    static constexpr std::array<std::string_view, 8> kTypes{"iso", "bin", "img", "chd", "cso",
                                                            "zso", "pbp", "elf"};
    const std::string type = ExtensionOf(file_name);
    return !type.empty() && std::find(kTypes.begin(), kTypes.end(), type) != kTypes.end();
}

bool IsGameArchive(const std::string& file_name) {
    using Mods::Archive::Kind;
    const std::string type = ExtensionOf(file_name);
    return (type == "zip" && Mods::Archive::Opens(Kind::Zip)) ||
           (type == "7z" && Mods::Archive::Opens(Kind::SevenZip));
}

SetResult InstallGameSet(const GameSet& set, const std::atomic_bool* cancel,
                         std::atomic_int* percent) {
    std::error_code ec;
    const fs::path out = fs::path(set.work) / "files";
    fs::remove_all(out, ec);
    const std::string error =
        Mods::Archive::Extract(set.archive, out.string(), set.max_bytes, cancel, percent, kMaxFiles);
    const auto finish = [&](SetResult result) {
        fs::remove_all(out, ec);
        return result;
    };
    if (!error.empty()) {
        // (The reason only: it names no file.)
        VR_LOG_WARNING("online: a game's zip: %s", error.c_str());
        return finish(error == "Cancelled"                                 ? SetResult::Cancelled
                      : error.starts_with("Not enough free space") ||
                              error.starts_with("Cannot make a work folder") ? SetResult::Disk
                                                                             : SetResult::Unusable);
    }
    // The game's folder in the zip, if it has one of its own.
    fs::path root = out;
    for (int depth = 0; depth < 4; depth++) {
        std::vector<fs::directory_entry> entries;
        for (const auto& entry : fs::directory_iterator(root, ec)) {
            entries.push_back(entry);
            if (entries.size() > 1) {
                break;
            }
        }
        if (entries.size() != 1 || !entries[0].is_directory(ec)) {
            break;
        }
        root = entries[0].path();
    }
    if (!CheckSet(root, set.listed, set.own_playlists)) {
        VR_LOG_WARNING("online: a game's zip: its files are no whole game, or lead out of it");
        return finish(SetResult::Unusable);
    }
    if (set.flat) {
        return finish(MoveFlat(root, set.target));
    }
    if (fs::exists(fs::symlink_status(set.target, ec))) {
        return finish(SetResult::Exists);
    }
    fs::create_directories(fs::path(set.target).parent_path(), ec);
    ec.clear();
    fs::rename(root, set.target, ec);
    return finish(ec ? SetResult::Disk : SetResult::Installed);
}

} // namespace PSXR::VR::Online
