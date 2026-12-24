// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Direct drawing's file: on for Dragon Quest VIII, off for every other game and for none.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "vr/direct_drawing.h"

namespace DD = PSXR::VR::DirectDrawing;

static int g_failures = 0;
static void Check(const char* what, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    g_failures += ok ? 0 : 1;
}
static std::string Read(const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() /
                                      ("psxr-direct-drawing-" + std::to_string(std::hash<std::string>{}(__TIME__)));
    std::filesystem::create_directories(dir);
    const std::string file = (dir / "turnip-options").string();

    Check("Dragon Quest VIII (USA): sysmem", DD::Write(file, "SLUS-21207") && Read(file) == "sysmem\n");
    Check("the game gone: empty, the file still there",
          DD::Write(file, "") && std::filesystem::exists(file) && Read(file).empty());
    Check("Dragon Quest VIII (Europe): sysmem", DD::Write(file, "SLES-53974") && Read(file) == "sysmem\n");
    Check("another PS2 game after it: empty", DD::Write(file, "SLUS-20733") && Read(file).empty());
    Check("Dragon Quest VIII's Premium Disc (a video disc) is not the game", !DD::HelpsGame("SLPM-62490"));
    Check("part of a serial is no game", !DD::HelpsGame("SLUS-2120"));
    Check("a folder that is not there: said", !DD::Write((dir / "none" / "file").string(), "SLUS-21207"));

    std::filesystem::remove_all(dir);
    return g_failures == 0 ? 0 : 1;
}
