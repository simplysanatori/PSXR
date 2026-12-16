// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR covers: the PNG reader against PSXR's own PNG writer, the three PlayStation repositories,
// the file-name match (Azahar's BestMatch) for the test games' names, and the per-game key.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "vr/covers/cover_feed.h"
#include "vr/covers/cover_png.h"
#include "vr/covers/frame_covers.h"
#include "vr/ui/png_write.h"

using namespace PSXR::VR::Covers;

static int failures = 0;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "covers_test: %s:%d: %s\n", __FILE__, __LINE__, #x);              \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

int main() {
    // The reader against the writer: RGBA and opaque.
    const auto dir = std::filesystem::temp_directory_path() / "psxr_covers_test";
    std::filesystem::create_directories(dir);
    for (const bool alpha : {true, false}) {
        const unsigned w = 37, h = 19;
        std::vector<uint8_t> rgba(w * h * 4);
        for (std::size_t i = 0; i < rgba.size(); i++) {
            rgba[i] = static_cast<uint8_t>((i * 7 + i / 13) & 0xFF);
        }
        if (!alpha) {
            for (std::size_t i = 3; i < rgba.size(); i += 4) {
                rgba[i] = 255;
            }
        }
        const std::string file = (dir / (alpha ? "a.png" : "o.png")).string();
        CHECK(PSXR::VR::Png::Write(file, rgba, w, h, alpha));
        std::ifstream in(file, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), {});
        const auto image = DecodePng(bytes);
        CHECK(image && image->w == static_cast<int>(w) && image->h == static_cast<int>(h));
        CHECK(image && image->rgba == rgba);
    }
    std::filesystem::remove_all(dir);
    CHECK(!DecodePng("not a png"));
    CHECK(!DecodePng(std::string("\x89PNG\r\n\x1a\n", 8) + std::string(40, '\0')));

    // The repositories and names.
    const auto ps1 = SourceFor(Common::GameSystem::PS1, "Crash Bandicoot (USA)");
    CHECK(ps1 && ps1->path ==
                     "/libretro-thumbnails/Sony_-_PlayStation/master/Named_Boxarts/"
                     "Crash%20Bandicoot%20%28USA%29.png");
    const auto ps2 = SourceFor(Common::GameSystem::PS2, "Dragon Quest VIII (USA)");
    CHECK(ps2 && ps2->path.find("/Sony_-_PlayStation_2/") != std::string::npos);
    const auto psp = SourceFor(Common::GameSystem::PSP, "Final Fantasy III (USA) (En,Fr,Es) (PSN)");
    CHECK(psp && psp->path.find("/Sony_-_PlayStation_Portable/") != std::string::npos);
    CHECK(!SourceFor(Common::GameSystem::PS2, "tokimeki-best")); // no tag: the names list finds it

    // The names list's match (Azahar's), for names other than the file's.
    const std::vector<std::string> names = {
        "Dragon Quest VIII - Journey of the Cursed King (USA)",
        "Dragon Quest VIII - Sora to Umi to Daichi to Norowareshi Himegimi (Japan, Asia)",
        "Final Fantasy III (USA)", "Final Fantasy III (Japan)"};
    const auto dq8 = BestMatch(names, "Dragon Quest VIII (USA)");
    std::printf("Dragon Quest VIII (USA) -> %s\n", dq8 ? dq8->c_str() : "(none)");
    const auto ff3 = BestMatch(names, "Final Fantasy III (USA) (En,Fr,Es) (PSN)");
    std::printf("Final Fantasy III (USA) (En,Fr,Es) (PSN) -> %s\n", ff3 ? ff3->c_str() : "(none)");
    CHECK(ff3 && *ff3 == "Final Fantasy III (USA)");

    // The key: stable, never 0, by system and name.
    CHECK(KeyOf(Common::GameSystem::PS2, "a") == KeyOf(Common::GameSystem::PS2, "a"));
    CHECK(KeyOf(Common::GameSystem::PS2, "a") != KeyOf(Common::GameSystem::PS1, "a"));
    CHECK(KeyOf(Common::GameSystem::PS2, "a") != 0);

    std::printf("covers_test: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
