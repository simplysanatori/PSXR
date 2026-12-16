// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: the Cheats segment's Download for PS1 and PSP games, ported from Azahar VR
// release/v1.6.0-rc3 (c00087c07) src/frame_cores/cheat_db.{h,cpp} (its DS, GBA and Game Boy
// download). The cheats are libretro-database's (github.com/libretro/libretro-database, cht/,
// CC-BY-SA-4.0): never bundled or re-hosted, one file for the game fetched from a pinned commit
// when the player asks.
//
// Which file is the game's comes from the index in the ps-game-fixes repo (cheats/libretro-
// index.tsv, at a pinned commit): the disc serial, the cht file's size and SHA-256 (checked after
// the download), and its name. A game with no serial (a PSP .chd has none) may match by its title
// or file name, and only when one file has that name; the result says so ("Matched by Name").
//
// What changes from Azahar's: the index's lines ("psxr-cheat-index 1": console, serial, size,
// SHA-256, name instead of system, game code, ROM CRC32, name), the systems (PS1 GameShark codes
// "8009E538 6300", PSP CWCheat lines "_L 0x... 0x..."), and the checksum of the file.

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace PSXR::VR::Mods::CheatDb {

/// The pins. The index and the cheat files are only ever read at these commits.
inline constexpr const char* kFixesCommit = "48f59566efcff694622edc72f1faa17ccea82f96";
inline constexpr const char* kCreditText = "Cheats: libretro-database, CC-BY-SA-4.0";
inline constexpr std::size_t kMaxIndexBytes = 4 * 1024 * 1024;
inline constexpr std::size_t kMaxIndexEntries = 30000;
inline constexpr std::size_t kMaxChtBytes = 1024 * 1024;
inline constexpr int kMaxCheats = 2000;
inline constexpr std::size_t kMaxNameLength = 120;
inline constexpr std::size_t kMaxFileNameLength = 200;

enum class System { Ps1, Psp };
const char* SystemDir(System system); ///< "Sony - PlayStation"
const char* SystemTag(System system); ///< "ps1"

struct IndexEntry {
    System system = System::Ps1;
    std::string serial;
    uint64_t size = 0;
    std::string sha256;
    std::string name; ///< the cht file's name without ".cht"
};
struct Index {
    std::string libretro_commit;
    std::vector<IndexEntry> entries;
};
struct IndexParse {
    Index index;
    int skipped = 0;
    std::string error;
};
IndexParse ParseIndex(std::string_view text);

struct Match {
    const IndexEntry* entry = nullptr;
    bool by_name = false;
};
/// By serial (a GameShark file first, where there are several); else by `title` or `stem` against
/// the files' names without their bracketed parts, when exactly one file has that name.
Match FindMatch(const Index& index, System system, std::string_view serial, std::string_view title,
                std::string_view stem);

std::string IndexUrl(std::string_view fixes_commit);
std::string ChtUrl(std::string_view libretro_commit, System system, std::string_view file_name);

struct Cheat {
    std::string name;
    std::string code;     ///< one code a line: "8009E538 6300" (PS1), "_L 0x... 0x..." (PSP)
    std::string category; ///< RC3: the heading above it in the file
};
struct ChtParse {
    std::vector<Cheat> cheats;
    int skipped = 0;
    bool truncated = false;
};
ChtParse ParseCht(std::string_view text, System system);
/// A code as ParseCht keeps it; "" when it is not one for the system.
std::string NormalizeCode(std::string_view raw, System system);

struct Result {
    std::vector<Cheat> cheats;
    bool found = false;
    bool by_name = false;
    int skipped = 0;
    std::string file;  ///< the cht file's name
    std::string error; ///< non-empty: nothing could be fetched
};
/// A GET of `url` with a size cap: the body, or why not (an `error`).
struct Fetched {
    int status = 0;
    std::string body;
    std::string error;
};
using HttpGet = std::function<Fetched(const std::string& url, std::size_t max_bytes)>;

/// Finds and fetches the game's cheat file (blocking; off the XR and core threads).
Result Download(const HttpGet& get, System system, std::string_view serial, std::string_view title,
                std::string_view stem, std::string_view fixes_commit = kFixesCommit);

} // namespace PSXR::VR::Mods::CheatDb
