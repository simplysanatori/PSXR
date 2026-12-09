// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// StereoScreen: off by default, the start options, the toggle and back, the menu's writes reaching
// the core, a core with no 3D left alone, nothing written as Immersive.

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "vr/menu/menu_settings.h"
#include "vr/settings_keys.h"
#include "vr/stereo/stereo_screen.h"

namespace {

int g_failed = 0;
const char* g_name = "";

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, g_name, #cond); \
            g_failed++;                                                              \
        }                                                                            \
    } while (0)

using namespace PSXR::VR;

/// A core that has armsx2_stereo (PS2) or not (PS1, PSP).
struct FakeCore {
    bool has_stereo = true;
    std::vector<std::string> sets; ///< the values it was given, in order
    StereoScreen::SetCoreOption Setter() {
        return [this](const std::string& key, const std::string& value) {
            if (!has_stereo || key != StereoScreen::kPs2Option) {
                return false;
            }
            sets.push_back(value);
            return true;
        };
    }
};

void DefaultOff() {
    g_name = "default off";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    StereoScreen s(store, "Dragon Quest VIII (USA)");
    CHECK(!s.On());
    std::map<std::string, std::string> opts;
    s.AddStartOptions(&opts);
    CHECK(opts[StereoScreen::kPs2Option] == StereoScreen::kOff);
    // The command line's value stays.
    std::map<std::string, std::string> given{{StereoScreen::kPs2Option, StereoScreen::kOn}};
    s.AddStartOptions(&given);
    CHECK(given[StereoScreen::kPs2Option] == StereoScreen::kOn);
    // The row: PS2 only, per game, a switch, off.
    const UI::SettingRow& row = UI::GetSettingRow(UI::SettingId::Geometry3D);
    CHECK(row.key == Keys::kGeometry3D);
    CHECK(row.consoles == UI::Consoles::PS2);
    CHECK(row.scope == UI::Scope::PerGame);
    CHECK(row.kind == UI::RowKind::Switch);
    CHECK(row.default_value == 0.0);
}

void ToggleAndBack() {
    g_name = "toggle and back";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    const std::string game = "Dragon Quest VIII (USA)";
    StereoScreen s(store, game);
    CHECK(s.Toggle() == StereoScreen::Result::NoCore);
    FakeCore core;
    s.Attach(core.Setter());
    CHECK(s.Toggle() == StereoScreen::Result::On);
    CHECK(s.On());
    CHECK(store.GetBool(UI::PerGameKey(Keys::kGeometry3D, game), false));
    CHECK(!store.GetBool(Keys::kGeometry3D, true)); // the global value stays off
    CHECK(!core.sets.empty() && core.sets.back() == StereoScreen::kOn);
    CHECK(s.Toggle() == StereoScreen::Result::Off);
    CHECK(!s.On());
    CHECK(core.sets.back() == StereoScreen::kOff);
    CHECK(s.Toggle() == StereoScreen::Result::On);
    CHECK(core.sets.back() == StereoScreen::kOn);
    // Display is never set to Immersive by the toggle.
    CHECK(store.GetInt(Keys::kDisplay, Keys::kDisplayStereoScreen) == Keys::kDisplayStereoScreen);
    CHECK(store.GetInt(UI::PerGameKey(Keys::kDisplay, game), Keys::kDisplayStereoScreen) ==
          Keys::kDisplayStereoScreen);
    // Another game keeps the global value.
    StereoScreen other(store, "Dragon Ball Z - Budokai Tenkaichi 3 (USA)");
    CHECK(!other.On());
}

void MenuReachesCore() {
    g_name = "menu reaches core";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    const std::string game = "Dragon Quest VIII (USA)";
    StereoScreen s(store, game);
    FakeCore core;
    s.Attach(core.Setter());
    // The menu's global switch.
    UI::WriteSetting(store, UI::SettingId::Geometry3D, 1.0, UI::Scope::Global, game);
    CHECK(s.On());
    CHECK(!core.sets.empty() && core.sets.back() == StereoScreen::kOn);
    // The game's own value wins over the global one.
    UI::WriteSetting(store, UI::SettingId::Geometry3D, 0.0, UI::Scope::PerGame, game);
    CHECK(!s.On());
    CHECK(core.sets.back() == StereoScreen::kOff);
    // Use Global Values: back to the global one.
    UI::UseGlobalValues(store, UI::MenuSection::Display, game);
    CHECK(s.On());
    CHECK(core.sets.back() == StereoScreen::kOn);
    // Detached: nothing more reaches it.
    s.Attach({});
    const size_t n = core.sets.size();
    UI::WriteSetting(store, UI::SettingId::Geometry3D, 0.0, UI::Scope::Global, game);
    CHECK(core.sets.size() == n);
}

void CoreWithoutStereo() {
    g_name = "core without stereo";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    const std::string game = "Crash Bandicoot (USA)";
    StereoScreen s(store, game);
    FakeCore core;
    core.has_stereo = false;
    s.Attach(core.Setter());
    CHECK(s.Toggle() == StereoScreen::Result::NoStereo);
    CHECK(!s.On());
    SettingValue v;
    CHECK(!store.Get(UI::PerGameKey(Keys::kGeometry3D, game), &v));
}

} // namespace

int main() {
    DefaultOff();
    ToggleAndBack();
    MenuReachesCore();
    CoreWithoutStereo();
    std::printf("%s\n", g_failed ? "FAILED" : "all passed");
    return g_failed ? 1 : 0;
}
