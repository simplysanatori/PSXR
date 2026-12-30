// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The serial readers (disc_id.h) and the folder scan (game_scan.h) on disc images this test
// makes itself: ISO9660 volumes with a SYSTEM.CNF or a PARAM.SFO, as .iso, raw .bin (Mode 1 and
// Mode 2), .cue, .m3u, .cso and .pbp, and CHD headers. No game data.

#include <zlib.h>

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "vr/settings_store.h"
#include "vr/shell/disc_id.h"
#include "vr/shell/game_scan.h"

using namespace PSXR::VR;
using namespace PSXR::VR::Games;
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

namespace {
int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                                  \
    do {                                                                                          \
        g_checks++;                                                                               \
        if (!(c)) {                                                                               \
            g_failed++;                                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                              \
        }                                                                                         \
    } while (0)

constexpr size_t kSector = 2048;
fs::path s_chd_disc; ///< what the test's CHD reader finds in every .chd

void Put32Both(uint8_t* p, uint32_t v) { // ISO9660 both-endian
    for (int i = 0; i < 4; i++) {
        p[i] = static_cast<uint8_t>(v >> (8 * i));
        p[7 - i] = static_cast<uint8_t>(v >> (8 * i));
    }
}

void PutLe32(Bytes& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        b[at + i] = static_cast<uint8_t>(v >> (8 * i));
    }
}

void PutBe32(Bytes& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        b[at + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
    }
}

void PutBe64(Bytes& b, size_t at, uint64_t v) {
    PutBe32(b, at, static_cast<uint32_t>(v >> 32));
    PutBe32(b, at + 4, static_cast<uint32_t>(v));
}

/// A directory record; returns its length.
size_t Record(uint8_t* at, const std::string& name, uint32_t lba, uint32_t size, bool dir) {
    const size_t len = 33 + name.size() + ((33 + name.size()) % 2);
    std::memset(at, 0, len);
    at[0] = static_cast<uint8_t>(len);
    Put32Both(at + 2, lba);
    Put32Both(at + 10, size);
    at[25] = dir ? 2 : 0;
    at[32] = static_cast<uint8_t>(name.size());
    std::memcpy(at + 33, name.data(), name.size());
    return len;
}

/// An ISO9660 volume with these files ("NAME" or "DIR/NAME", one level of folders), 2048-byte
/// sectors. Names get ";1" as on a real disc.
Bytes MakeIso(const std::vector<std::pair<std::string, std::string>>& files) {
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> dirs; // "" is root
    for (const auto& [path, data] : files) {
        const size_t slash = path.find('/');
        if (slash == std::string::npos) {
            dirs[""].push_back({path, data});
        } else {
            dirs[path.substr(0, slash)].push_back({path.substr(slash + 1), data});
        }
    }
    dirs[""]; // the root always
    // Sectors: 16 PVD, 17 terminator, 18 root, then one per subfolder, then the files.
    std::map<std::string, uint32_t> dir_lba;
    uint32_t next = 18;
    dir_lba[""] = next++;
    for (auto& [name, list] : dirs) {
        if (!name.empty()) {
            dir_lba[name] = next++;
        }
    }
    std::map<std::string, uint32_t> file_lba; // "dir/name"
    for (auto& [dir, list] : dirs) {
        for (auto& [name, data] : list) {
            file_lba[dir + "/" + name] = next;
            next += static_cast<uint32_t>((data.size() + kSector - 1) / kSector);
        }
    }
    Bytes img(static_cast<size_t>(next + 2) * kSector, 0);
    uint8_t* pvd = &img[16 * kSector];
    pvd[0] = 1;
    std::memcpy(pvd + 1, "CD001", 5);
    pvd[6] = 1;
    Record(pvd + 156, std::string(1, '\0'), dir_lba[""], kSector, true);
    uint8_t* term = &img[17 * kSector];
    term[0] = 255;
    std::memcpy(term + 1, "CD001", 5);
    for (auto& [dir, list] : dirs) {
        uint8_t* d = &img[dir_lba[dir] * kSector];
        size_t at = Record(d, std::string(1, '\0'), dir_lba[dir], kSector, true);
        at += Record(d + at, std::string(1, '\1'), dir_lba[""], kSector, true);
        if (dir.empty()) {
            for (auto& [sub, l] : dirs) {
                if (!sub.empty()) {
                    at += Record(d + at, sub, dir_lba[sub], kSector, true);
                }
            }
        }
        for (auto& [name, data] : list) {
            const uint32_t lba = file_lba[dir + "/" + name];
            at += Record(d + at, name + ";1", lba, static_cast<uint32_t>(data.size()), false);
            std::memcpy(&img[lba * kSector], data.data(), data.size());
        }
    }
    return img;
}

/// 2352-byte sectors: sync, header, (Mode 2: subheader), the 2048 bytes, zeros.
Bytes ToRaw(const Bytes& iso, int mode) {
    const size_t sectors = iso.size() / kSector;
    Bytes raw(sectors * 2352, 0);
    for (size_t i = 0; i < sectors; i++) {
        uint8_t* s = &raw[i * 2352];
        s[0] = 0;
        std::memset(s + 1, 0xff, 10);
        s[11] = 0;
        s[15] = static_cast<uint8_t>(mode);
        std::memcpy(s + (mode == 2 ? 24 : 16), &iso[i * kSector], kSector);
    }
    return raw;
}

/// CISO v1, 2048-byte blocks, raw deflate except the first block (stored).
Bytes ToCso(const Bytes& iso) {
    const uint32_t blocks = static_cast<uint32_t>(iso.size() / kSector);
    Bytes out(24 + (blocks + 1) * 4, 0);
    std::memcpy(out.data(), "CISO", 4);
    PutLe32(out, 4, 24);
    PutLe32(out, 8, static_cast<uint32_t>(iso.size()));
    PutLe32(out, 16, kSector);
    out[20] = 1;
    for (uint32_t b = 0; b < blocks; b++) {
        const size_t pos = out.size();
        if (b == 0) {
            PutLe32(out, 24 + b * 4, static_cast<uint32_t>(pos) | 0x80000000u);
            out.insert(out.end(), iso.begin(), iso.begin() + kSector);
            continue;
        }
        PutLe32(out, 24 + b * 4, static_cast<uint32_t>(pos));
        z_stream z{};
        deflateInit2(&z, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
        Bytes buf(kSector * 2);
        z.next_in = const_cast<uint8_t*>(&iso[b * kSector]);
        z.avail_in = kSector;
        z.next_out = buf.data();
        z.avail_out = static_cast<uInt>(buf.size());
        deflate(&z, Z_FINISH);
        buf.resize(buf.size() - z.avail_out);
        deflateEnd(&z);
        out.insert(out.end(), buf.begin(), buf.end());
    }
    PutLe32(out, 24 + blocks * 4, static_cast<uint32_t>(out.size()));
    return out;
}

/// A PARAM.SFO with string values.
Bytes MakeSfo(const std::vector<std::pair<std::string, std::string>>& values) {
    Bytes keys, data;
    std::vector<std::array<uint32_t, 3>> e; // key offset, len, data offset
    for (const auto& [k, v] : values) {
        e.push_back({static_cast<uint32_t>(keys.size()), static_cast<uint32_t>(v.size() + 1),
                     static_cast<uint32_t>(data.size())});
        keys.insert(keys.end(), k.begin(), k.end());
        keys.push_back(0);
        data.insert(data.end(), v.begin(), v.end());
        data.resize(data.size() + 4 - v.size() % 4, 0);
    }
    while (keys.size() % 4) {
        keys.push_back(0);
    }
    const uint32_t key_table = static_cast<uint32_t>(20 + 16 * values.size());
    const uint32_t data_table = key_table + static_cast<uint32_t>(keys.size());
    Bytes sfo(data_table, 0);
    std::memcpy(sfo.data(), "\0PSF", 4);
    sfo[4] = 1;
    sfo[5] = 1;
    PutLe32(sfo, 8, key_table);
    PutLe32(sfo, 12, data_table);
    PutLe32(sfo, 16, static_cast<uint32_t>(values.size()));
    for (size_t i = 0; i < e.size(); i++) {
        const size_t at = 20 + i * 16;
        sfo[at] = static_cast<uint8_t>(e[i][0]);
        sfo[at + 1] = static_cast<uint8_t>(e[i][0] >> 8);
        sfo[at + 2] = 0x04;
        sfo[at + 3] = 0x02;
        PutLe32(sfo, at + 4, e[i][1]);
        PutLe32(sfo, at + 8, e[i][1] + 3);
        PutLe32(sfo, at + 12, e[i][2]);
    }
    std::memcpy(&sfo[key_table], keys.data(), keys.size());
    sfo.insert(sfo.end(), data.begin(), data.end());
    return sfo;
}

Bytes MakePbp(const Bytes& sfo) {
    Bytes out(40, 0);
    std::memcpy(out.data(), "\0PBP", 4);
    PutLe32(out, 4, 0x10000);
    const uint32_t end = static_cast<uint32_t>(40 + sfo.size());
    PutLe32(out, 8, 40);
    for (int i = 1; i < 8; i++) {
        PutLe32(out, 8 + i * 4, end);
    }
    out.insert(out.end(), sfo.begin(), sfo.end());
    return out;
}

/// A CHD v5 header with one metadata entry, no hunks.
Bytes MakeChd(const char tag[4]) {
    Bytes out(124 + 16 + 8, 0);
    std::memcpy(out.data(), "MComprHD", 8);
    PutBe32(out, 8, 124);
    PutBe32(out, 12, 5);
    PutBe64(out, 48, 124);
    std::memcpy(&out[124], tag, 4);
    out[124 + 7] = 8; // length
    return out;
}

std::string Bytes2(const Bytes& b) {
    return std::string(b.begin(), b.end());
}

void Write(const fs::path& path, const Bytes& data) {
    fs::create_directories(path.parent_path());
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

void WriteText(const fs::path& path, const std::string& text) {
    Write(path, Bytes(text.begin(), text.end()));
}

const std::string kPs2Cnf = "BOOT2 = cdrom0:\\SLUS_209.46;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n";
const std::string kPs1Cnf = "BOOT=cdrom:\\SCUS_949.00;1\r\nTCB=4\r\nEVENT=10\r\n";

void TestParsers() {
    CHECK(SerialFromBootPath("cdrom0:\\SLUS_209.46;1") == "SLUS-20946");
    CHECK(SerialFromBootPath("cdrom:\\SCUS_949.00;1") == "SCUS-94900");
    CHECK(SerialFromBootPath("cdrom:SLES_123.45;1") == "SLES-12345");
    CHECK(SerialFromBootPath("cdrom:\\\\slps_012.34;1") == "SLPS-01234");
    CHECK(SerialFromBootPath("cdrom:\\MAIN.EXE;1").empty());
    CHECK(SerialFromBootPath("cdrom0:\\SLUS_2094.6;1").empty() == false); // digits counted, dots dropped
    CHECK(SerialFromBootPath("cdrom0:\\SLUS_20.9;1").empty());
    CHECK(SerialFromDiscId("ULUS10041") == "ULUS-10041");
    CHECK(SerialFromDiscId("NPUH10065") == "NPUH-10065");
    CHECK(SerialFromDiscId("UL10041").empty());

    std::string serial;
    DiscSystem system = DiscSystem::Unknown;
    CHECK(ParseSystemCnf(kPs2Cnf, &serial, &system) && serial == "SLUS-20946" &&
          system == DiscSystem::PS2);
    CHECK(ParseSystemCnf(kPs1Cnf, &serial, &system) && serial == "SCUS-94900" &&
          system == DiscSystem::PS1);
    CHECK(!ParseSystemCnf("VMODE = PAL\n", &serial, &system));

    const Bytes sfo = MakeSfo({{"CATEGORY", "UG"}, {"DISC_ID", "ULUS10041"}, {"TITLE", "Test"}});
    std::string v;
    CHECK(ParamSfoValue(sfo, "DISC_ID", &v) && v == "ULUS10041");
    CHECK(ParamSfoValue(sfo, "TITLE", &v) && v == "Test");
    CHECK(!ParamSfoValue(sfo, "NOPE", &v));
    CHECK(!ParamSfoValue(Bytes(8, 0), "DISC_ID", &v));

    CHECK(FileStem("/a/b/Crash Bandicoot (USA).m3u") == "Crash Bandicoot (USA)");
    CHECK(FileStem("game") == "game");
    CHECK(PerGameKey("VR/screen_curve", "SLUS-20946") == "Game/SLUS-20946/VR/screen_curve");
}

void TestImages(const fs::path& dir) {
    const Bytes ps2 = MakeIso({{"SYSTEM.CNF", kPs2Cnf}, {"SLUS_209.46", std::string(5000, 'x')}});
    const Bytes ps1 = MakeIso({{"SYSTEM.CNF", kPs1Cnf}, {"SCUS_949.00", std::string(100, 'y')}});
    const Bytes psp = MakeIso({{"UMD_DATA.BIN", "ULUS-10041|0000|0001|G"},
                               {"PSP_GAME/PARAM.SFO", Bytes2(MakeSfo({{"DISC_ID", "ULUS10041"}}))}});

    Write(dir / "ps2.iso", ps2);
    DiscId id = ReadDiscId((dir / "ps2.iso").string());
    CHECK(id.serial == "SLUS-20946" && id.system == DiscSystem::PS2 && id.how == "SYSTEM.CNF BOOT2");

    Write(dir / "ps1-mode2.bin", ToRaw(ps1, 2));
    id = ReadDiscId((dir / "ps1-mode2.bin").string());
    CHECK(id.serial == "SCUS-94900" && id.system == DiscSystem::PS1 && id.how == "SYSTEM.CNF BOOT");

    Write(dir / "ps2-mode1.bin", ToRaw(ps2, 1));
    id = ReadDiscId((dir / "ps2-mode1.bin").string());
    CHECK(id.serial == "SLUS-20946" && id.system == DiscSystem::PS2);

    Write(dir / "ps1-plain.bin", ps1); // a .bin of 2048-byte sectors
    CHECK(ReadDiscId((dir / "ps1-plain.bin").string()).serial == "SCUS-94900");

    WriteText(dir / "ps1.cue", "FILE \"ps1-mode2.bin\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n");
    id = ReadDiscId((dir / "ps1.cue").string());
    CHECK(id.serial == "SCUS-94900" && id.system == DiscSystem::PS1);

    WriteText(dir / "ps1.m3u", "# discs\nps1.cue\n");
    CHECK(ReadDiscId((dir / "ps1.m3u").string()).serial == "SCUS-94900");

    Write(dir / "psp.iso", psp);
    id = ReadDiscId((dir / "psp.iso").string());
    CHECK(id.serial == "ULUS-10041" && id.system == DiscSystem::PSP && id.how == "PARAM.SFO DISC_ID");

    Write(dir / "psp.cso", ToCso(psp));
    id = ReadDiscId((dir / "psp.cso").string());
    CHECK(id.serial == "ULUS-10041" && id.system == DiscSystem::PSP);

    Write(dir / "ps2.cso", ToCso(ps2));
    CHECK(ReadDiscId((dir / "ps2.cso").string()).serial == "SLUS-20946");

    Write(dir / "EBOOT.PBP", MakePbp(MakeSfo({{"CATEGORY", "UG"}, {"DISC_ID", "NPUH10065"}})));
    id = ReadDiscId((dir / "EBOOT.PBP").string());
    CHECK(id.serial == "NPUH-10065" && id.system == DiscSystem::PSP);
    Write(dir / "ps1/EBOOT.PBP", MakePbp(MakeSfo({{"CATEGORY", "ME"}, {"DISC_ID", "SLUS00067"}})));
    id = ReadDiscId((dir / "ps1/EBOOT.PBP").string());
    CHECK(id.serial == "SLUS-00067" && id.system == DiscSystem::PS1);

    Write(dir / "cd.chd", MakeChd("CHT2"));
    id = ReadDiscId((dir / "cd.chd").string());
    CHECK(id.serial.empty() && id.chd_known && id.chd_cd);
    Write(dir / "dvd.chd", MakeChd("DVD "));
    id = ReadDiscId((dir / "dvd.chd").string());
    CHECK(id.serial.empty() && id.chd_known && !id.chd_cd);

    // No disc, no serial: the reason is there for the log.
    Write(dir / "bios.bin", Bytes(512 * 1024, 0x5a));
    id = ReadDiscId((dir / "bios.bin").string());
    CHECK(id.serial.empty() && id.system == DiscSystem::Unknown && !id.how.empty());
    Write(dir / "nocnf.iso", MakeIso({{"README.TXT", "hi"}}));
    id = ReadDiscId((dir / "nocnf.iso").string());
    CHECK(id.serial.empty() && id.how == "no SYSTEM.CNF or PARAM.SFO");
    CHECK(ReadDiscId((dir / "missing.iso").string()).serial.empty());
    Write(dir / "cut.iso", Bytes(ps2.begin(), ps2.begin() + 17 * kSector));
    CHECK(ReadDiscId((dir / "cut.iso").string()).serial.empty());
}

void TestScan(const fs::path& dir) {
    const Bytes ps2 = MakeIso({{"SYSTEM.CNF", kPs2Cnf}});
    const Bytes ps1 = MakeIso({{"SYSTEM.CNF", kPs1Cnf}});
    const Bytes psp = MakeIso({{"PSP_GAME/PARAM.SFO", Bytes2(MakeSfo({{"DISC_ID", "ULUS10041"}}))}});
    Write(dir / "lib/psx/Game One (USA).bin", ToRaw(ps1, 2));
    WriteText(dir / "lib/psx/Game One (USA).cue", "FILE \"Game One (USA).bin\" BINARY\n");
    Write(dir / "lib/psx/.PSX_CHD/Game Two (USA).chd", MakeChd("CHT2"));
    WriteText(dir / "lib/psx/Game Two (USA).m3u", ".PSX_CHD/Game Two (USA).chd\n");
    Write(dir / "lib/ps2/Game Three (USA).chd", MakeChd("DVD "));
    Write(dir / "lib/ps2/Game Four (Europe).iso", ps2);
    Write(dir / "lib/ps2/ps2_bios/scph.bin", Bytes(64 * 1024, 0x11));
    Write(dir / "lib/psp/Game Five (USA).chd", MakeChd("DVD "));
    Write(dir / "lib/psp/Game Six.cso", ToCso(psp));
    Write(dir / "lib/other/Game Seven.chd", MakeChd("CHT2"));
    Write(dir / "lib/other/notes.txt", Bytes(10, 'a'));
    Write(dir / "lib/.stversions/Game Four (Europe).iso", ps2);

    const std::vector<Found> games =
        ScanFolders({(dir / "lib/other").string()}, {(dir / "lib").string()});
    std::map<std::string, const Found*> by_title;
    for (const auto& g : games) {
        by_title[g.title] = &g;
    }
    CHECK(games.size() == 7);
    using Common::GameSystem;
    const auto is = [&](const char* title, GameSystem system) {
        return by_title.count(title) && by_title[title]->system == system;
    };
    CHECK(is("Game One", GameSystem::PS1));
    CHECK(by_title.count("Game One") && by_title["Game One"]->path.ends_with(".cue") &&
          by_title["Game One"]->game_id == "SCUS-94900" && by_title["Game One"]->region == "USA");
    CHECK(is("Game Two", GameSystem::PS1));
    CHECK(is("Game Three", GameSystem::PS2));
    CHECK(is("Game Four", GameSystem::PS2));
    CHECK(by_title.count("Game Four") && by_title["Game Four"]->game_id == "SLUS-20946");
    CHECK(is("Game Five", GameSystem::PSP)); // a DVD CHD in a folder named psp
    CHECK(is("Game Six", GameSystem::PSP));
    CHECK(is("Game Seven", GameSystem::PS1)); // a CD CHD, no folder name to go by

    // With a reader the disc decides where the folder says nothing or not what the medium is; the key stays the file's.
    {
        s_chd_disc = dir / "lib/other/disc.iso";
        const auto system_of = [&](const char* path) {
            const std::string p = (dir / path).string();
            return SystemOf(p, ReadDiscId(p));
        };
        SetChdReader([](const std::string&, std::string* why) { return OpenDiscSectors(s_chd_disc.string(), why); });
        Write(s_chd_disc, ps2);
        CHECK(system_of("lib/other/Game Seven.chd") == GameSystem::PS2);   // a PS2 game on a CD
        CHECK(system_of("lib/psx/Game Two (USA).m3u") == GameSystem::PS1); // folder and medium agree: not asked
        Write(s_chd_disc, ps1);
        CHECK(system_of("lib/other/Game Seven.chd") == GameSystem::PS1);
        Write(dir / "lib/ps2/Game Eight.chd", MakeChd("CHT2"));
        CHECK(system_of("lib/ps2/Game Eight.chd") == GameSystem::PS1); // a PS1 game among the PS2 ones
        CHECK(ReadDiscId((dir / "lib/ps2/Game Eight.chd").string()).serial.empty());
        fs::remove(s_chd_disc); // unreadable: the folder's name again
        CHECK(system_of("lib/ps2/Game Eight.chd") == GameSystem::PS2);
        SetChdReader(nullptr);
        fs::remove(dir / "lib/ps2/Game Eight.chd");
    }

    CHECK(SplitFolders("/a\n/b;/c\r\n\n") == (std::vector<std::string>{"/a", "/b", "/c"}));

    // The library: a scan at Start, another when a folder setting changes.
    MemorySettingsStore store;
    store.Set("GameList/RecursivePaths", (dir / "lib/ps2").string());
    std::mutex m;
    std::vector<size_t> sizes;
    {
        GameLibrary lib(store, [&](FrameXr::Menu::GamesList list) {
            std::scoped_lock lock{m};
            sizes.push_back(list->games.size());
        });
        lib.Start();
        lib.WaitIdle();
        store.Set("GameList/Paths", (dir / "lib/psp").string());
        lib.WaitIdle();
    }
    CHECK(sizes.size() == 2 && sizes[0] == 2 && sizes[1] == 4);
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / ("psxr-disc-test-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    TestParsers();
    TestImages(dir);
    TestScan(dir);
    fs::remove_all(dir);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
