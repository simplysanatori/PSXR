// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/achievements/game_hash.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <vector>

#include "rhash/md5.h"

#include "vr/mods/chd_disc.h"
#include "vr/shell/disc_id.h"

namespace PSXR::VR::Achievements {

namespace {

constexpr uint32_t kSector = 2048;
constexpr uint32_t kMaxHashed = 64 * 1024 * 1024; // hash_disc.c MAX_BUFFER_SIZE
constexpr std::size_t kMaxName = 63;

class Md5 {
public:
    Md5() { md5_init(&state); }
    void Add(const void* data, std::size_t size) {
        md5_append(&state, static_cast<const md5_byte_t*>(data), static_cast<int>(size));
    }
    std::string Hex() {
        md5_byte_t digest[16];
        md5_finish(&state, digest);
        std::string out;
        for (const md5_byte_t b : digest) {
            out += "0123456789abcdef"[b >> 4];
            out += "0123456789abcdef"[b & 15];
        }
        return out;
    }

private:
    md5_state_t state;
};

/// rc_hash_cd_file: `size` bytes from sector `lba`; false: its first sector can't be read.
bool AddFile(Md5& md5, Games::DiscSectors& disc, uint32_t lba, uint32_t size) {
    uint8_t s[kSector];
    size = std::min(size, kMaxHashed);
    for (uint32_t at = 0; at == 0 || at < size; at += kSector) {
        if (!disc.Read(lba + at / kSector, s)) {
            return at != 0;
        }
        md5.Add(s, std::min(size - at, kSector));
    }
    return true;
}

/// rc_hash_find_playstation_executable: the name after BOOT or BOOT2, as SYSTEM.CNF has it.
std::string BootName(Games::DiscSectors& disc, const char* key, const char* prefix) {
    uint32_t lba = 0, size = 0;
    uint8_t s[kSector];
    if (!Games::FindDiscFile(disc, "SYSTEM.CNF", &lba, &size) || !disc.Read(lba, s)) {
        return {};
    }
    s[kSector - 1] = 0;
    const auto space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
    for (const char* p = reinterpret_cast<const char*>(s); *p;) {
        if (std::strncmp(p, key, std::strlen(key)) == 0) {
            p += std::strlen(key);
            for (; space(*p); p++) {
            }
            if (*p == '=') {
                for (p++; space(*p); p++) {
                }
                if (std::strncmp(p, prefix, std::strlen(prefix)) == 0) {
                    p += std::strlen(prefix);
                }
                for (; *p == '\\'; p++) {
                }
                const char* end = p;
                for (; *end && !space(*end) && *end != ';'; end++) {
                }
                return std::string(p, end).substr(0, kMaxName);
            }
        }
        for (; *p && *p != '\n'; p++) {
        }
        if (*p) {
            p++;
        }
    }
    return {};
}

bool Find(Games::DiscSectors& disc, std::string name, uint32_t* lba, uint32_t* size) {
    std::replace(name.begin(), name.end(), '\\', '/');
    return !name.empty() && Games::FindDiscFile(disc, name, lba, size);
}

std::string FromPlayStation(Games::DiscSectors& disc, bool ps2, std::string* why) {
    std::string name = ps2 ? BootName(disc, "BOOT2", "cdrom0:") : BootName(disc, "BOOT", "cdrom:");
    uint32_t lba = 0, size = 0;
    if (!Find(disc, name, &lba, &size)) {
        name = "PSX.EXE";
        if (ps2 || !Find(disc, name, &lba, &size)) {
            *why = "no boot file on the disc";
            return {};
        }
    }
    uint8_t s[kSector];
    if (!disc.Read(lba, s)) {
        *why = "the boot file can't be read";
        return {};
    }
    if (!ps2 && std::memcmp(s, "PS-X EXE", 7) == 0) {
        // Its header says how long it is, itself not counted.
        size = (s[28] | (s[29] << 8) | (s[30] << 16) | (static_cast<uint32_t>(s[31]) << 24)) + kSector;
    }
    Md5 md5;
    md5.Add(name.data(), name.size());
    AddFile(md5, disc, lba, size);
    return md5.Hex();
}

std::string FromPsp(Games::DiscSectors& disc, std::string* why) {
    Md5 md5;
    for (const char* name : {"PSP_GAME/PARAM.SFO", "PSP_GAME/SYSDIR/EBOOT.BIN"}) {
        uint32_t lba = 0, size = 0;
        if (!Games::FindDiscFile(disc, name, &lba, &size) || !AddFile(md5, disc, lba, size)) {
            *why = std::string("no ") + name;
            return {};
        }
    }
    return md5.Hex();
}

std::string FromWholeFile(const std::string& path, std::string* why) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        *why = "can't open the file";
        return {};
    }
    Md5 md5;
    std::vector<char> part(1 << 20);
    for (uint32_t left = kMaxHashed; left > 0;) {
        f.read(part.data(), static_cast<std::streamsize>(std::min<std::size_t>(left, part.size())));
        const auto n = static_cast<std::size_t>(f.gcount());
        if (n == 0) {
            break;
        }
        md5.Add(part.data(), n);
        left -= static_cast<uint32_t>(n);
    }
    return md5.Hex();
}

std::string Extension(const std::string& path) {
    const std::size_t dot = path.find_last_of("./\\");
    std::string ext = dot == std::string::npos || path[dot] != '.' ? std::string() : path.substr(dot + 1);
    for (char& c : ext) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return ext;
}

} // namespace

std::string GameHash(Console console, const std::string& game_path, std::string* why) {
    const std::string path = Games::DiscFileOf(game_path);
    const std::string ext = Extension(path);
    if (ext == "pbp") {
        if (console == Console::PSP) {
            return FromWholeFile(path, why);
        }
        *why = "a PS1 game in a PBP isn't read here";
        return {};
    }
    const std::unique_ptr<Games::DiscSectors> disc =
        ext == "chd" ? Mods::OpenChdSectors(path, why) : Games::OpenDiscSectors(path, why);
    if (!disc) {
        return {};
    }
    return console == Console::PSP ? FromPsp(*disc, why)
                                   : FromPlayStation(*disc, console == Console::PS2, why);
}

} // namespace PSXR::VR::Achievements
