// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PSXR android: IniFileSettingsStore, the settings kept between runs.

#include <cstdio>
#include <filesystem>
#include <map>
#include <unistd.h>
#include <string>

#include "vr/settings_store.h"

namespace {
int g_failed = 0;
int g_checks = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                   \
            g_failed++;                                                                            \
        }                                                                                          \
    } while (0)
} // namespace

int main(int, char** argv) {
    using namespace PSXR::VR;
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("psxr-ini-test-" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    const std::string file = (dir / "config" / "psxr.ini").string();
    (void)argv;

    // Round trip of every type, odd names and strings.
    std::map<std::string, SettingValue> values = {
        {"VR/audio_volume", int64_t{80}},
        {"VR/audio_mute", true},
        {"VR/screen_distance", 2.0},
        {"VR/scale", 1.25},
        {"VR/fast_forward_audio", std::string{"sped_up"}},
        {"VR/game_folders_recursive", std::string{"/sdcard/PSXR/roms\n/storage/A \"B\"\\C"}},
        {"VR/number_as_text", std::string{"123"}},
        {"Game//sdcard/PSXR/roms/a=b.chd/VR/geometry_3d", false},
        {"plain", std::string{""}},
    };
    const auto back = IniFileSettingsStore::Parse(IniFileSettingsStore::Format(values));
    CHECK(back == values);

    { // A game's own value, else the global one, else the fallback; no game: the global one.
        MemorySettingsStore s;
        CHECK(DoubleFor(s, "G", "VR/a", 1.5) == 1.5);
        s.Set("VR/a", 2.5);
        s.Set("VR/b", int64_t{3});
        s.Set("VR/c", true);
        s.Set("VR/d", std::string{"all"});
        CHECK(DoubleFor(s, "G", "VR/a", 1.5) == 2.5);
        CHECK(StringFor(s, "G", "VR/d", "") == "all");
        s.Set(PerGameKey("VR/a", "G"), 0.0);
        s.Set(PerGameKey("VR/b", "G"), int64_t{4});
        s.Set(PerGameKey("VR/c", "G"), false);
        s.Set(PerGameKey("VR/d", "G"), std::string{"own"});
        CHECK(DoubleFor(s, "G", "VR/a", 1.5) == 0.0 && DoubleFor(s, "", "VR/a", 1.5) == 2.5);
        CHECK(IntFor(s, "G", "VR/b", 0) == 4 && IntFor(s, "H", "VR/b", 0) == 3);
        CHECK(!BoolFor(s, "G", "VR/c", true) && BoolFor(s, "", "VR/c", false));
        CHECK(StringFor(s, "G", "VR/d", "") == "own" && StringFor(s, "", "VR/d", "") == "all");
    }

    {
        IniFileSettingsStore store;
        store.Set("VR/before_open", int64_t{1}); // the command line, before Open
        CHECK(store.Open(file));                  // no file yet: empty, and made
        CHECK(std::filesystem::exists(file));
        store.Set("VR/audio_volume", int64_t{55});
        store.Set("VR/game_folders_recursive", std::string{"/a\n/b"});
        store.Set("VR/screen_distance", 1.5);
        store.Erase("VR/before_open");
    }
    {
        IniFileSettingsStore store;
        CHECK(store.Open(file));
        CHECK(store.GetInt("VR/audio_volume", 0) == 55);
        CHECK(store.GetString("VR/game_folders_recursive", "") == "/a\n/b");
        CHECK(store.GetDouble("VR/screen_distance", 0) == 1.5);
        CHECK(store.GetInt("VR/before_open", -1) == -1);
        CHECK(!std::filesystem::exists(file + ".new"));
    }
    {
        // 0.1.0 wrote numbers with the system's decimal comma; as text they stay what they are.
        MemorySettingsStore s;
        s.Set("VR/x", std::string{"-1,25"});
        s.Set("VR/list", std::string{"1,2,3"});
        s.Set("VR/word", std::string{"a,b"});
        CHECK(s.GetDouble("VR/x", 9.0) == -1.25 && s.GetString("VR/x", "") == "-1,25");
        CHECK(s.GetDouble("VR/list", 9.0) == 9.0 && s.GetDouble("VR/word", 9.0) == 9.0);
        CHECK(CommaNumber("1,5e-05") == 1.5e-05 && !CommaNumber("5") && !CommaNumber(""));
    }
    std::filesystem::remove_all(dir);
    std::printf("settings_ini: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
