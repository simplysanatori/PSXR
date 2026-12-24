// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shell/disc_id.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>

namespace PSXR::VR::Games {

namespace {

constexpr uint32_t kSector = 2048;
constexpr uint32_t kRawSector = 2352;
constexpr uint32_t kMaxSmallFile = 64 * 1024; // SYSTEM.CNF, PARAM.SFO

uint32_t Le32(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint16_t Le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t Be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}
uint64_t Be64(const uint8_t* p) {
    return (static_cast<uint64_t>(Be32(p)) << 32) | Be32(p + 4);
}

std::string Lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string Upper(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n\"");
    if (a == std::string::npos) {
        return {};
    }
    const size_t b = s.find_last_not_of(" \t\r\n\"");
    return s.substr(a, b - a + 1);
}

std::string Extension(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return {};
    }
    return Lower(path.substr(dot + 1));
}

std::string Folder(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

bool ReadAt(std::ifstream& f, uint64_t offset, void* out, size_t size) {
    f.clear();
    f.seekg(static_cast<std::streamoff>(offset));
    f.read(static_cast<char*>(out), static_cast<std::streamsize>(size));
    return f.gcount() == static_cast<std::streamsize>(size);
}

// ---- Sectors -----------------------------------------------------------------------------

/// 2048-byte user data of a disc's sector, whatever the file stores per sector (disc_id.h).
using Sectors = DiscSectors;

/// .iso and a .bin that holds only user data: 2048 bytes a sector. Raw .bin and .img: 2352
/// bytes a sector, the user data after the sync and header (16 bytes, Mode 1) or the subheader
/// too (24 bytes, Mode 2 Form 1).
class FileSectors final : public Sectors {
public:
    FileSectors(std::ifstream f, uint32_t sector_size, uint32_t data_offset)
        : file{std::move(f)}, size{sector_size}, offset{data_offset} {}
    bool Read(uint32_t lba, uint8_t* out) override {
        return ReadAt(file, static_cast<uint64_t>(lba) * size + offset, out, kSector);
    }

private:
    std::ifstream file;
    uint32_t size, offset;
};

/// CISO v0/v1: blocks of `block_size`, each raw deflate or stored (top bit of its index).
class CsoSectors final : public Sectors {
public:
    static std::unique_ptr<CsoSectors> Open(std::ifstream f, std::string* why) {
        uint8_t h[24];
        if (!ReadAt(f, 0, h, sizeof(h)) || std::memcmp(h, "CISO", 4) != 0) {
            *why = "not a CISO file";
            return nullptr;
        }
        auto c = std::unique_ptr<CsoSectors>(new CsoSectors(std::move(f)));
        const uint64_t total = static_cast<uint64_t>(Le32(h + 8)) | (static_cast<uint64_t>(Le32(h + 12)) << 32);
        c->block_size = Le32(h + 16);
        const uint8_t version = h[20];
        c->align = h[21];
        if (version > 1 || c->block_size < kSector || c->block_size % kSector != 0 ||
            c->block_size > (1u << 20) || total == 0) {
            *why = "CISO version " + std::to_string(version) + " or block size not read here";
            return nullptr;
        }
        const uint64_t blocks = (total + c->block_size - 1) / c->block_size;
        if (blocks > (1u << 24)) {
            *why = "CISO index too large";
            return nullptr;
        }
        std::vector<uint8_t> raw((blocks + 1) * 4);
        if (!ReadAt(c->file, 24, raw.data(), raw.size())) {
            *why = "CISO index cut short";
            return nullptr;
        }
        c->index.resize(blocks + 1);
        for (size_t i = 0; i < c->index.size(); i++) {
            c->index[i] = Le32(&raw[i * 4]);
        }
        return c;
    }

    bool Read(uint32_t lba, uint8_t* out) override {
        const uint64_t byte = static_cast<uint64_t>(lba) * kSector;
        const uint64_t block = byte / block_size;
        if (block + 1 >= index.size()) {
            return false;
        }
        if (block != cached) {
            if (!Load(block)) {
                return false;
            }
            cached = block;
        }
        std::memcpy(out, data.data() + (byte % block_size), kSector);
        return true;
    }

private:
    explicit CsoSectors(std::ifstream f) : file{std::move(f)} {}

    bool Load(uint64_t block) {
        const bool plain = (index[block] & 0x80000000u) != 0;
        const uint64_t pos = static_cast<uint64_t>(index[block] & 0x7fffffffu) << align;
        const uint64_t end = static_cast<uint64_t>(index[block + 1] & 0x7fffffffu) << align;
        if (end < pos || end - pos > 2ull * block_size + 1024) {
            return false;
        }
        std::vector<uint8_t> in(static_cast<size_t>(end - pos));
        if (!ReadAt(file, pos, in.data(), in.size())) {
            return false;
        }
        data.assign(block_size, 0);
        if (plain) {
            std::memcpy(data.data(), in.data(), std::min<size_t>(in.size(), block_size));
            return in.size() >= block_size;
        }
        z_stream z{};
        if (inflateInit2(&z, -15) != Z_OK) {
            return false;
        }
        z.next_in = in.data();
        z.avail_in = static_cast<uInt>(in.size());
        z.next_out = data.data();
        z.avail_out = block_size;
        const int r = inflate(&z, Z_FINISH);
        const bool ok = (r == Z_STREAM_END || r == Z_BUF_ERROR || r == Z_OK) && z.avail_out == 0;
        inflateEnd(&z);
        return ok;
    }

    std::ifstream file;
    uint32_t block_size = 0;
    uint8_t align = 0;
    std::vector<uint32_t> index;
    std::vector<uint8_t> data;
    uint64_t cached = UINT64_MAX;
};

/// A disc image whose layout is found from its sector 16 (the primary volume descriptor).
std::unique_ptr<Sectors> OpenImage(const std::string& path, std::string* why) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        *why = "can't open " + path;
        return nullptr;
    }
    uint8_t pvd[8];
    if (ReadAt(f, 16ull * kSector, pvd, sizeof(pvd)) && pvd[0] == 1 &&
        std::memcmp(pvd + 1, "CD001", 5) == 0) {
        return std::make_unique<FileSectors>(std::move(f), kSector, 0);
    }
    static constexpr uint8_t kSync[12] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff,
                                          0xff, 0xff, 0xff, 0xff, 0xff, 0x00};
    uint8_t raw[32];
    if (ReadAt(f, 16ull * kRawSector, raw, sizeof(raw)) && std::memcmp(raw, kSync, 12) == 0) {
        const uint32_t offset = raw[15] == 2 ? 24 : 16;
        if (raw[offset] == 1 && std::memcmp(raw + offset + 1, "CD001", 5) == 0) {
            return std::make_unique<FileSectors>(std::move(f), kRawSector, offset);
        }
    }
    *why = "no ISO9660 volume";
    return nullptr;
}

// ---- ISO9660 -----------------------------------------------------------------------------

struct Entry {
    uint32_t lba = 0, size = 0;
    bool dir = false;
};

bool RootOf(Sectors& disc, Entry* root) {
    uint8_t s[kSector];
    if (!disc.Read(16, s) || s[0] != 1 || std::memcmp(s + 1, "CD001", 5) != 0) {
        return false;
    }
    const uint8_t* rec = s + 156;
    *root = {Le32(rec + 2), Le32(rec + 10), true};
    return true;
}

/// A name in a directory, any case, without its ";1".
bool FindIn(Sectors& disc, const Entry& dir, const std::string& name, Entry* out) {
    const std::string want = Upper(name);
    const uint32_t sectors = std::min<uint32_t>((dir.size + kSector - 1) / kSector, 64);
    uint8_t s[kSector];
    for (uint32_t i = 0; i < sectors; i++) {
        if (!disc.Read(dir.lba + i, s)) {
            return false;
        }
        for (uint32_t at = 0; at + 33 < kSector;) {
            const uint8_t len = s[at];
            if (len < 34 || at + len > kSector) {
                break; // the rest of this sector is padding
            }
            const uint8_t name_len = s[at + 32];
            if (33u + name_len <= len) {
                std::string n(reinterpret_cast<const char*>(s + at + 33), name_len);
                if (const size_t semi = n.find(';'); semi != std::string::npos) {
                    n.resize(semi);
                }
                if (!n.empty() && n.back() == '.') {
                    n.pop_back();
                }
                if (Upper(n) == want) {
                    *out = {Le32(s + at + 2), Le32(s + at + 10), (s[at + 25] & 2) != 0};
                    return true;
                }
            }
            at += len;
        }
    }
    return false;
}

/// A file by its path from the root ("PSP_GAME/PARAM.SFO").
bool FindPath(Sectors& disc, const std::string& path, Entry* out) {
    Entry at;
    if (!RootOf(disc, &at)) {
        return false;
    }
    size_t pos = 0;
    while (pos <= path.size()) {
        const size_t slash = path.find('/', pos);
        const std::string part = path.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (!at.dir || !FindIn(disc, at, part, &at)) {
            return false;
        }
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    *out = at;
    return !at.dir;
}

/// A file's bytes, at most kMaxSmallFile.
bool ReadFile(Sectors& disc, const std::string& path, std::vector<uint8_t>* out) {
    Entry at;
    if (!FindPath(disc, path, &at) || at.size > kMaxSmallFile) {
        return false;
    }
    out->assign(((at.size + kSector - 1) / kSector) * kSector, 0);
    for (uint32_t i = 0; i * kSector < at.size; i++) {
        if (!disc.Read(at.lba + i, out->data() + static_cast<size_t>(i) * kSector)) {
            return false;
        }
    }
    out->resize(at.size);
    return true;
}

/// PS1, PS2 or PSP from an ISO9660 volume.
DiscId FromVolume(Sectors& disc) {
    DiscId id;
    std::vector<uint8_t> data;
    if (ReadFile(disc, "PSP_GAME/PARAM.SFO", &data)) {
        id.system = DiscSystem::PSP;
        std::string disc_id;
        if (ParamSfoValue(data, "DISC_ID", &disc_id)) {
            id.serial = SerialFromDiscId(disc_id);
        }
        id.how = id.serial.empty() ? "PARAM.SFO has no DISC_ID that is a serial" : "PARAM.SFO DISC_ID";
        return id;
    }
    if (ReadFile(disc, "SYSTEM.CNF", &data)) {
        const std::string text(data.begin(), data.end());
        if (ParseSystemCnf(text, &id.serial, &id.system)) {
            id.how = id.system == DiscSystem::PS2 ? "SYSTEM.CNF BOOT2" : "SYSTEM.CNF BOOT";
        } else {
            id.how = "SYSTEM.CNF names no serial";
        }
        return id;
    }
    if (ReadFile(disc, "UMD_DATA.BIN", &data)) {
        id.system = DiscSystem::PSP;
        const std::string text(data.begin(), data.end());
        id.serial = SerialFromBootPath(text.substr(0, text.find('|')));
        id.how = id.serial.empty() ? "UMD_DATA.BIN names no serial" : "UMD_DATA.BIN";
        return id;
    }
    id.how = "no SYSTEM.CNF or PARAM.SFO";
    return id;
}

DiscId FromImage(const std::string& path) {
    std::string why;
    std::unique_ptr<Sectors> disc = OpenImage(path, &why);
    if (!disc) {
        DiscId id;
        id.how = why;
        return id;
    }
    return FromVolume(*disc);
}

DiscId FromCso(const std::string& path) {
    DiscId id;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        id.how = "can't open " + path;
        return id;
    }
    std::unique_ptr<CsoSectors> disc = CsoSectors::Open(std::move(f), &id.how);
    return disc ? FromVolume(*disc) : id;
}

/// A PBP's header: eight offsets, the first PARAM.SFO's. CATEGORY ME is a PS1 game.
DiscId FromPbp(const std::string& path) {
    DiscId id;
    std::ifstream f(path, std::ios::binary);
    uint8_t h[40];
    if (!f || !ReadAt(f, 0, h, sizeof(h)) || std::memcmp(h, "\0PBP", 4) != 0) {
        id.how = "not a PBP file";
        return id;
    }
    const uint32_t from = Le32(h + 8), to = Le32(h + 12);
    if (to <= from || to - from > kMaxSmallFile) {
        id.how = "PBP has no PARAM.SFO";
        return id;
    }
    std::vector<uint8_t> sfo(to - from);
    if (!ReadAt(f, from, sfo.data(), sfo.size())) {
        id.how = "PBP cut short";
        return id;
    }
    std::string category, disc_id;
    ParamSfoValue(sfo, "CATEGORY", &category);
    id.system = category == "ME" ? DiscSystem::PS1 : DiscSystem::PSP;
    if (ParamSfoValue(sfo, "DISC_ID", &disc_id)) {
        id.serial = SerialFromDiscId(disc_id);
    }
    id.how = id.serial.empty() ? "PARAM.SFO has no DISC_ID that is a serial" : "PBP PARAM.SFO DISC_ID";
    return id;
}

/// A CHD's metadata says CD ('CHT2', 'CHTR', 'CHCD') or DVD ('DVD '); its sectors are compressed.
DiscId FromChd(const std::string& path) {
    DiscId id;
    id.how = "CHD sectors are compressed: no serial read";
    std::ifstream f(path, std::ios::binary);
    uint8_t h[64];
    if (!f || !ReadAt(f, 0, h, sizeof(h)) || std::memcmp(h, "MComprHD", 8) != 0) {
        id.how = "not a CHD file";
        return id;
    }
    const uint32_t version = Be32(h + 12);
    uint64_t meta = version >= 5 ? Be64(h + 48) : version >= 3 ? Be64(h + 36) : 0;
    for (int i = 0; i < 64 && meta != 0; i++) {
        uint8_t m[16];
        if (!ReadAt(f, meta, m, sizeof(m))) {
            break;
        }
        const uint32_t tag = Be32(m);
        const auto is = [&](const char* t) { return tag == Be32(reinterpret_cast<const uint8_t*>(t)); };
        if (is("CHT2") || is("CHTR") || is("CHCD")) {
            id.chd_known = true;
            id.chd_cd = true;
            break;
        }
        if (is("DVD ")) {
            id.chd_known = true;
            id.chd_cd = false;
            break;
        }
        meta = Be64(m + 8);
    }
    return id;
}

/// The first FILE of a .cue.
std::string CueData(const std::string& path) {
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        const std::string t = Trim(line);
        if (Upper(t.substr(0, 5)) != "FILE ") {
            continue;
        }
        std::string name;
        const size_t q1 = t.find('"');
        const size_t q2 = q1 == std::string::npos ? std::string::npos : t.find('"', q1 + 1);
        if (q2 != std::string::npos) {
            name = t.substr(q1 + 1, q2 - q1 - 1);
        } else {
            name = t.substr(5, t.find(' ', 5) - 5);
        }
        return name.empty() || std::filesystem::path(name).is_absolute() ? name : Folder(path) + name;
    }
    return {};
}

/// The first disc of an .m3u.
std::string M3uFirst(const std::string& path) {
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        const std::string t = Trim(line);
        if (t.empty() || t[0] == '#') {
            continue;
        }
        return std::filesystem::path(t).is_absolute() ? t : Folder(path) + t;
    }
    return {};
}

DiscId Read(const std::string& path, int depth) {
    const std::string ext = Extension(path);
    if (depth > 2) {
        DiscId id;
        id.how = "playlists nest too deep";
        return id;
    }
    if (ext == "iso" || ext == "bin" || ext == "img") {
        return FromImage(path);
    }
    if (ext == "cso") {
        return FromCso(path);
    }
    if (ext == "pbp") {
        return FromPbp(path);
    }
    if (ext == "chd") {
        return FromChd(path);
    }
    if (ext == "cue" || ext == "m3u") {
        const std::string next = ext == "cue" ? CueData(path) : M3uFirst(path);
        if (next.empty()) {
            DiscId id;
            id.how = "no file in " + path;
            return id;
        }
        return Read(next, depth + 1);
    }
    DiscId id;
    id.how = ext.empty() ? "no extension" : "." + ext + " holds no disc";
    return id;
}

} // namespace

const char* DiscSystemName(DiscSystem system) {
    switch (system) {
    case DiscSystem::PS1:
        return "PS1";
    case DiscSystem::PS2:
        return "PS2";
    case DiscSystem::PSP:
        return "PSP";
    case DiscSystem::Unknown:
        break;
    }
    return "";
}

std::string SerialFromBootPath(const std::string& boot) {
    std::string s = Trim(boot);
    if (const size_t cut = s.find_last_of("\\/:"); cut != std::string::npos) {
        s = s.substr(cut + 1);
    }
    if (const size_t semi = s.find(';'); semi != std::string::npos) {
        s.resize(semi);
    }
    std::string letters, digits;
    size_t i = 0;
    for (; i < s.size() && std::isalpha(static_cast<unsigned char>(s[i])); i++) {
        letters += static_cast<char>(std::toupper(static_cast<unsigned char>(s[i])));
    }
    for (; i < s.size(); i++) {
        const char c = s[i];
        if (std::isdigit(static_cast<unsigned char>(c))) {
            digits += c;
        } else if (c != '_' && c != '-' && c != '.') {
            return {};
        }
    }
    if (letters.size() != 4 || digits.size() != 5) {
        return {};
    }
    return letters + "-" + digits;
}

std::string SerialFromDiscId(const std::string& disc_id) {
    return SerialFromBootPath(disc_id);
}

bool ParseSystemCnf(const std::string& text, std::string* serial, DiscSystem* system) {
    std::string boot, boot2;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find_first_of("\r\n", pos);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = Upper(Trim(line.substr(0, eq)));
        if (key == "BOOT2") {
            boot2 = Trim(line.substr(eq + 1));
        } else if (key == "BOOT") {
            boot = Trim(line.substr(eq + 1));
        }
    }
    if (!boot2.empty()) {
        *system = DiscSystem::PS2;
        *serial = SerialFromBootPath(boot2);
    } else if (!boot.empty()) {
        *system = DiscSystem::PS1;
        *serial = SerialFromBootPath(boot);
    } else {
        return false;
    }
    return !serial->empty();
}

bool ParamSfoValue(const std::vector<uint8_t>& sfo, const std::string& key, std::string* value) {
    if (sfo.size() < 20 || std::memcmp(sfo.data(), "\0PSF", 4) != 0) {
        return false;
    }
    const uint32_t keys = Le32(&sfo[8]), data = Le32(&sfo[12]), count = Le32(&sfo[16]);
    for (uint32_t i = 0; i < count && 20 + (i + 1) * 16 <= sfo.size(); i++) {
        const uint8_t* e = &sfo[20 + i * 16];
        const size_t key_at = static_cast<size_t>(keys) + Le16(e);
        if (key_at >= sfo.size()) {
            continue;
        }
        const char* k = reinterpret_cast<const char*>(&sfo[key_at]);
        const size_t key_len = strnlen(k, sfo.size() - key_at);
        if (std::string(k, key_len) != key) {
            continue;
        }
        const uint16_t format = Le16(e + 2);
        const uint32_t len = Le32(e + 4);
        const size_t at = static_cast<size_t>(data) + Le32(e + 12);
        if (at + len > sfo.size()) {
            return false;
        }
        if (format == 0x0404 && len >= 4) {
            *value = std::to_string(Le32(&sfo[at]));
        } else {
            const char* v = reinterpret_cast<const char*>(&sfo[at]);
            *value = std::string(v, strnlen(v, len));
        }
        return true;
    }
    return false;
}

std::string FileStem(const std::string& path) {
    std::string name = path;
    if (const size_t slash = name.find_last_of("/\\"); slash != std::string::npos) {
        name = name.substr(slash + 1);
    }
    if (const size_t dot = name.find_last_of('.'); dot != std::string::npos && dot > 0) {
        name.resize(dot);
    }
    return name;
}

DiscId ReadDiscId(const std::string& path) {
    return Read(path, 0);
}

DiscId ReadDiscIdFrom(DiscSectors& disc) {
    return FromVolume(disc);
}

std::unique_ptr<DiscSectors> OpenDiscSectors(const std::string& path, std::string* why) {
    if (Extension(path) != "cso") {
        return OpenImage(path, why);
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        *why = "can't open the file";
        return nullptr;
    }
    return CsoSectors::Open(std::move(f), why);
}

bool FindDiscFile(DiscSectors& disc, const std::string& path, uint32_t* lba, uint32_t* size) {
    Entry at;
    if (!FindPath(disc, path, &at)) {
        return false;
    }
    *lba = at.lba;
    *size = at.size;
    return true;
}

std::string DiscFileOf(const std::string& path) {
    std::string at = path;
    for (int depth = 0; depth <= 2; depth++) {
        const std::string ext = Extension(at);
        if (ext != "cue" && ext != "m3u") {
            return at;
        }
        at = ext == "cue" ? CueData(at) : M3uFirst(at);
        if (at.empty()) {
            return {};
        }
    }
    return {};
}

} // namespace PSXR::VR::Games
