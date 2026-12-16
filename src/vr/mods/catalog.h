// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: the ps-game-fixes catalogue's mods (catalog/mods.json), PS-specific (pnach, gameshark,
// cwcheat, settings, disc_patch; builtin and rpcs3_patch are the PS3's and are skipped). Azahar's
// core/mods/catalog.cpp reads the 3DS catalogue's own kinds; the rules kept from it: hostile input
// dropped entry by entry with a warning, ids checked, https links only. The catalogue's format is
// its AGENTS.md ("An entry", "mods: kind", "source").

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace PSXR::VR::Mods::Catalog {

struct Setting {
    std::string emulator; ///< "pcsx2", "duckstation", "ppsspp"
    std::string section;
    std::string key;
    std::string value;
};

enum class Kind { Pnach, Gameshark, Cwcheat, Settings, DiscPatch };

struct Mod {
    std::string id;
    std::string console; ///< "ps1", "ps2", "psp"
    Kind kind = Kind::Pnach;
    std::string category;
    std::string name;
    std::string title;
    std::vector<std::string> serials;
    std::vector<std::string> crcs; ///< PS2: the ELF CRCs, upper-case hex
    std::string author;
    std::string author_url;
    std::string licence;
    std::string homepage;
    std::string updated;
    std::string notes;
    bool verified = false;
    bool recommended = false;
    std::vector<std::string> lines;
    std::vector<Setting> settings;
    std::string aspect;
    // disc_patch
    std::string format;     ///< "tkp", "xdelta", "ppf", "ips", "bps"; "" not checked yet
    std::string url;        ///< source "https": the file; "" when it is only a link
    std::string sha256;
    uint64_t size = 0;

    bool IsCheat() const { return category == "cheat"; }
    bool ServesSerial(std::string_view serial) const;
    /// PS2: no CRC listed, or `crc` is one of them.
    bool FitsCrc(std::string_view crc) const;
};

struct Mods {
    int schema = 1;
    std::vector<Mod> mods;
    const Mod* Find(std::string_view id) const;
};

std::optional<Mods> Parse(std::string_view json, std::string* error = nullptr,
                          std::vector<std::string>* warnings = nullptr);

constexpr std::size_t kMaxBytes = 8u * 1024 * 1024;
/// The live catalogue (the owner's repo, main) and its two files.
constexpr const char* kRepo = "simplysanatori/ps-game-fixes";
std::string Url(std::string_view ref, std::string_view file); ///< raw.githubusercontent.com

} // namespace PSXR::VR::Mods::Catalog
