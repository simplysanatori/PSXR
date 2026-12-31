// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which files the setup wizard and the BIOS page call a PS1 BIOS (vr/pcsx2/ps1_bios.h): files this test makes itself,
// no BIOS.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "vr/pcsx2/ps1_bios.h"

namespace fs = std::filesystem;

namespace {
int g_failed = 0;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            g_failed++;                                                                                                \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                   \
        }                                                                                                              \
    } while (0)

void Write(const fs::path& path, std::size_t size, bool stamp) {
    std::string data(size, '\0');
    if (stamp) {
        data.replace(0x108, 32, "Sony Computer Entertainment Inc.");
    }
    std::ofstream(path, std::ios::binary) << data;
}
} // namespace

int main() {
    using namespace PSXR::Ps1Bios;
    const std::string folder = "ps1_bios_test é プ";
    const fs::path dir = fs::temp_directory_path() / PathOf(folder);
    fs::remove_all(dir);
    fs::create_directories(dir / "sub");
    const std::u8string utf8 = dir.u8string();
    const std::string path(utf8.begin(), utf8.end());

    CHECK(InFolder(path).empty());
    CHECK(InFolder(path + "/missing").empty());
    Write(dir / "scph5501.bin", 512 * 1024, false);        // a PS1 BIOS's name and size, nothing of one in it
    Write(dir / "scph39001.bin", 4 * 1024 * 1024, true);   // a PS2 one has the same stamp
    Write(dir / "sub" / "bios.bin", 512 * 1024, true);     // PCSX2 looks in no folder below either
    CHECK(InFolder(path).empty());
    Write(dir / PathOf("mein BIOS é.rom"), 512 * 1024, true); // any name
    Write(dir / "a.bin", 512 * 1024, true);
    CHECK(InFolder(path) == (std::vector<std::string>{"a.bin", "mein BIOS é.rom"}));

    fs::remove_all(dir);
    std::printf("ps1_bios: %s\n", g_failed ? "FAILED" : "passed");
    return g_failed ? 1 : 0;
}
