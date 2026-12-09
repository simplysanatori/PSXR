// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// StereoScreen (host3d): Off by default, Geometry 3D's old switch still read, the start options
// per console, the chord between Off and the game's mode, the menu's writes reaching the core, a
// core with no 3D left alone, the read-backs (has_3d, immersive_ok) in Caps and in the options,
// Z-Buffer 3D's settings to the sink, the 3D rows' locks and choices.

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "vr/menu/menu_settings.h"
#include "vr/menu/menu_settings_3d.h"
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

std::vector<std::string> Steps(int from, int to) {
    std::vector<std::string> v;
    for (int i = from; i <= to; i += 10) {
        v.push_back(std::to_string(i));
    }
    return v;
}

/// A core with the options of the Wave 2 cores (PS1 DuckStation, PS2 ARMSX2, PSP PPSSPP).
struct FakeCore {
    std::map<std::string, std::vector<std::string>> options;
    std::map<std::string, std::string> values;    ///< what it was given last
    std::map<std::string, std::string> read_back; ///< what it says about the game
    std::vector<std::pair<std::string, std::string>> sets;
    bool hmd = false;

    static FakeCore Ps1() {
        FakeCore c;
        c.options["psxr_ps1_stereo"] = {"disabled", "geometry", "zbuffer"};
        c.options["psxr_ps1_immersive"] = {"disabled", "enabled"};
        c.options["psxr_ps1_stereo_separation"] = Steps(0, 200);
        c.options["psxr_ps1_stereo_convergence"] = Steps(-100, 100);
        c.options["psxr_ps1_hud_depth"] = Steps(-50, 50);
        c.options["psxr_ps1_3d_fov"] = Steps(100, 160);
        c.options["psxr_depth"] = {"disabled", "enabled"};
        return c;
    }
    static FakeCore Ps2() {
        FakeCore c;
        c.options["armsx2_stereo"] = {"disabled", "enabled"};
        return c;
    }
    static FakeCore Psp() {
        FakeCore c;
        c.options["psxr_psp_vr"] = {"disabled", "stereo", "immersive"};
        c.options["psxr_psp_stereo_separation"] = Steps(0, 200);
        c.options["psxr_psp_stereo_convergence"] = Steps(-100, 100);
        c.options["psxr_depth"] = {"disabled", "enabled"};
        return c;
    }
    StereoScreen::CoreAccess Access() {
        StereoScreen::CoreAccess a;
        a.set = [this](const std::string& k, const std::string& v) {
            if (!options.count(k)) {
                return false;
            }
            values[k] = v;
            sets.emplace_back(k, v);
            return true;
        };
        a.values = [this](const std::string& k) {
            auto it = options.find(k);
            return it == options.end() ? std::vector<std::string>{} : it->second;
        };
        a.read_back = [this](const std::string& k) {
            auto it = read_back.find(k);
            return it == read_back.end() ? std::string() : it->second;
        };
        a.set_hmd = [this](bool on) { hmd = on; };
        return a;
    }
};

const std::string kDq8 = "SLUS-21207";
const std::string kCrash = "SCUS-94900";

void DefaultOff() {
    g_name = "default off";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    StereoScreen s(store, kDq8, "PS2");
    CHECK(!s.On());
    std::map<std::string, std::string> opts;
    s.AddStartOptions(&opts);
    CHECK(opts[StereoScreen::kPs2Option] == StereoScreen::kOff);
    CHECK(opts[StereoScreen::kDepthOption] == StereoScreen::kOff);
    // The command line's value stays.
    std::map<std::string, std::string> given{{StereoScreen::kPs2Option, StereoScreen::kOn}};
    s.AddStartOptions(&given);
    CHECK(given[StereoScreen::kPs2Option] == StereoScreen::kOn);
    // The row: every console, per game, Off / Z-Buffer 3D / Geometry 3D, Off.
    const UI::SettingRow& row = UI::GetSettingRow(UI::SettingId::ThreeDConversion);
    CHECK(row.key == Keys::kThreeDConversion);
    CHECK(row.label == "3D Conversion");
    CHECK(row.consoles == UI::Consoles::All);
    CHECK(row.scope == UI::Scope::PerGame);
    CHECK(row.options.size() == 3 && row.options[1].label == "Z-Buffer 3D" &&
          row.options[2].label == "Geometry 3D");
    CHECK(row.default_value == Keys::kThreeDOff);
}

void OldSwitchRead() {
    g_name = "old switch read";
    {
        // --vr-set VR/geometry_3d=true (vr-stereo's runs): the global Geometry 3D.
        MemorySettingsStore store;
        UI::SetDefaults(store);
        store.Set(Keys::kGeometry3D, true);
        StereoScreen s(store, kDq8, "PS2");
        CHECK(s.Chosen() == StereoScreen::Mode::Geometry);
        std::map<std::string, std::string> opts;
        s.AddStartOptions(&opts);
        CHECK(opts[StereoScreen::kPs2Option] == StereoScreen::kOn);
        // Moved to 3D Conversion, once: the menu shows it, and Off there stays Off.
        CHECK(store.GetInt(Keys::kThreeDConversion, 0) == Keys::kThreeDGeometry);
        CHECK(!store.GetBool(Keys::kGeometry3D, true));
    }
    {
        // A game's own switch, off over a global on, and on.
        MemorySettingsStore store;
        UI::SetDefaults(store);
        store.Set(UI::PerGameKey(Keys::kGeometry3D, kDq8), true);
        store.Set(UI::PerGameKey(Keys::kGeometry3D, "other"), false);
        StereoScreen s(store, kDq8, "PS2");
        CHECK(s.Chosen() == StereoScreen::Mode::Geometry);
        CHECK(store.GetInt(UI::PerGameKey(Keys::kThreeDConversion, kDq8), 0) ==
              Keys::kThreeDGeometry);
        StereoScreen o(store, "other", "PS2");
        CHECK(o.Chosen() == StereoScreen::Mode::Off);
    }
}

void ConsolesOptions() {
    g_name = "options per console";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    {
        FakeCore core = FakeCore::Ps1();
        StereoScreen s(store, kCrash, "PS1");
        s.Attach(core.Access());
        UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDGeometry,
                         UI::Scope::PerGame, kCrash);
        CHECK(core.values["psxr_ps1_stereo"] == "geometry");
        CHECK(core.values["psxr_depth"] == "disabled");
        CHECK(core.values["psxr_ps1_stereo_separation"] == "100"); // 3D Depth 50
        UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDZBuffer,
                         UI::Scope::PerGame, kCrash);
        CHECK(core.values["psxr_ps1_stereo"] == "zbuffer");
        CHECK(core.values["psxr_depth"] == "enabled");
        UI::WriteSetting(store, UI::SettingId::HudDepth, -30, UI::Scope::PerGame, kCrash);
        CHECK(core.values["psxr_ps1_hud_depth"] == "-30");
        UI::WriteSetting(store, UI::SettingId::ThreeDFov, 130, UI::Scope::PerGame, kCrash);
        CHECK(core.values["psxr_ps1_3d_fov"] == "130");
        // A value between the core's steps goes to the nearest.
        UI::WriteSetting(store, UI::SettingId::ThreeDDepth, 33, UI::Scope::PerGame, kCrash);
        CHECK(core.values["psxr_ps1_stereo_separation"] == "70"); // 66 -> 70
        // Options the core doesn't have aren't sent.
        CHECK(!core.values.count("psxr_ps1_dominant_eye"));
        // Immersive: only once the core says the game has it.
        UI::WriteSetting(store, UI::SettingId::Display, Keys::kDisplayImmersive,
                         UI::Scope::PerGame, kCrash);
        CHECK(core.values["psxr_ps1_immersive"] == "disabled");
        CHECK(!core.hmd);
        core.read_back["psxr_ps1_immersive_ok"] = "true";
        s.Poll();
        CHECK(core.values["psxr_ps1_immersive"] == "enabled");
        CHECK(core.values["psxr_ps1_stereo"] == "disabled");
        CHECK(core.values["psxr_depth"] == "disabled");
        CHECK(core.hmd);
        core.read_back["psxr_ps1_immersive_ok"] = "false";
        s.Poll();
        CHECK(core.values["psxr_ps1_immersive"] == "disabled");
        CHECK(core.values["psxr_ps1_stereo"] == "zbuffer");
        s.Attach(StereoScreen::CoreAccess{});
    }
    {
        FakeCore core = FakeCore::Psp();
        StereoScreen s(store, "NPUH10125", "PSP");
        s.Attach(core.Access());
        CHECK(core.values["psxr_psp_vr"] == "disabled");
        UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDGeometry,
                         UI::Scope::PerGame, "NPUH10125");
        CHECK(core.values["psxr_psp_vr"] == "stereo");
        UI::WriteSetting(store, UI::SettingId::Convergence, 40, UI::Scope::PerGame, "NPUH10125");
        CHECK(core.values["psxr_psp_stereo_convergence"] == "40");
        core.read_back["psxr_psp_immersive_ok"] = "true";
        UI::WriteSetting(store, UI::SettingId::Display, Keys::kDisplayImmersive,
                         UI::Scope::PerGame, "NPUH10125");
        CHECK(core.values["psxr_psp_vr"] == "immersive");
        s.Attach(StereoScreen::CoreAccess{});
    }
}

void ToggleAndBack() {
    g_name = "toggle and back";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    StereoScreen s(store, kCrash, "PS1");
    CHECK(s.Toggle() == StereoScreen::Result::NoCore);
    FakeCore core = FakeCore::Ps1();
    s.Attach(core.Access());
    // Off -> Geometry 3D (the first mode the core has) -> Off.
    CHECK(s.Toggle() == StereoScreen::Result::On);
    CHECK(s.Chosen() == StereoScreen::Mode::Geometry);
    CHECK(core.values["psxr_ps1_stereo"] == "geometry");
    CHECK(s.Toggle() == StereoScreen::Result::Off);
    CHECK(core.values["psxr_ps1_stereo"] == "disabled");
    // The game's chosen mode comes back: Z-Buffer 3D.
    UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDZBuffer,
                     UI::Scope::PerGame, kCrash);
    CHECK(s.Toggle() == StereoScreen::Result::Off);
    CHECK(s.Toggle() == StereoScreen::Result::On);
    CHECK(s.Chosen() == StereoScreen::Mode::ZBuffer);
    CHECK(core.values["psxr_depth"] == "enabled");
    // Kept as the game's own value; the global one stays Off; Display never Immersive.
    CHECK(store.GetInt(Keys::kThreeDConversion, -1) == Keys::kThreeDOff);
    CHECK(store.GetInt(UI::PerGameKey(Keys::kDisplay, kCrash), Keys::kDisplayStereoScreen) ==
          Keys::kDisplayStereoScreen);
    StereoScreen other(store, "SCUS-94426", "PS1");
    CHECK(!other.On());
    s.Attach(StereoScreen::CoreAccess{});
}

void CoreWithoutStereo() {
    g_name = "core without stereo";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    StereoScreen s(store, kCrash, "PS1");
    FakeCore core; // no options at all
    s.Attach(core.Access());
    CHECK(s.Toggle() == StereoScreen::Result::NoStereo);
    CHECK(!s.On());
    SettingValue v;
    CHECK(!store.Get(UI::PerGameKey(Keys::kThreeDConversion, kCrash), &v));
    // Old form: a core reached by its option only (PS2 vr-stereo's).
    StereoScreen p(store, kDq8, "PS2");
    std::vector<std::string> got;
    p.Attach([&](const std::string& k, const std::string& val) {
        if (k != StereoScreen::kPs2Option) {
            return false;
        }
        got.push_back(val);
        return true;
    });
    CHECK(p.Toggle() == StereoScreen::Result::On);
    CHECK(!got.empty() && got.back() == StereoScreen::kOn);
    p.Attach(StereoScreen::SetCoreOption{});
}

void CapsAndRows() {
    g_name = "caps and rows";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    StereoScreen s(store, kCrash, "PS1");
    CHECK(!s.Caps().known);
    FakeCore core = FakeCore::Ps1();
    s.Attach(core.Access());
    ThreeDCaps c = s.Caps();
    CHECK(c.known && c.geometry && c.zbuffer && c.has_3d && !c.immersive_ok);
    CHECK(c.geometry_hud_depth && c.geometry_fov && !c.geometry_dominant_eye);
    core.read_back["psxr_ps1_has_3d"] = "false";
    c = s.Caps();
    CHECK(!c.has_3d);

    UI::SettingState st;
    st.has_game = true;
    st.scope = UI::Scope::PerGame;
    st.console = UI::Console::PS1;
    st.three_d = c;
    const UI::SettingRow& conv = UI::GetSettingRow(UI::SettingId::ThreeDConversion);
    // A 2D game: only Off.
    CHECK(UI::GetOptions(conv, st).size() == 1);
    st.three_d.has_3d = true;
    CHECK(UI::GetOptions(conv, st).size() == 3);
    // Off: the tuning rows say why they're locked.
    st.Set(UI::SettingId::ThreeDConversion, Keys::kThreeDOff);
    CHECK(UI::GetLock(UI::GetSettingRow(UI::SettingId::HudDepth), st) == UI::Lock::No3D);
    // Z-Buffer 3D: all but 3D Field of View.
    st.Set(UI::SettingId::ThreeDConversion, Keys::kThreeDZBuffer);
    CHECK(UI::GetLock(UI::GetSettingRow(UI::SettingId::HudDepth), st) == UI::Lock::None);
    CHECK(UI::GetLock(UI::GetSettingRow(UI::SettingId::WindowParallax), st) == UI::Lock::None);
    CHECK(UI::GetLock(UI::GetSettingRow(UI::SettingId::ThreeDFov), st) == UI::Lock::Not3DMode);
    // Geometry 3D: what the core has (PS1: no Dominant Eye; nobody takes Window Parallax).
    st.Set(UI::SettingId::ThreeDConversion, Keys::kThreeDGeometry);
    CHECK(UI::GetLock(UI::GetSettingRow(UI::SettingId::ThreeDFov), st) == UI::Lock::None);
    CHECK(UI::GetLock(UI::GetSettingRow(UI::SettingId::DominantEye), st) == UI::Lock::Not3DMode);
    CHECK(UI::GetLock(UI::GetSettingRow(UI::SettingId::WindowParallax), st) ==
          UI::Lock::Not3DMode);
    CHECK(!UI::ExplainLock(UI::Lock::No3D).empty());
    // One mode only (PSP today, PS2 until its depth): "Stereoscopic 3D", Off / On.
    st.three_d.zbuffer = false;
    std::vector<const UI::SettingRow*> rows = UI::GetRows(UI::MenuSection::Display, st);
    const UI::SettingRow* shown = nullptr;
    for (const UI::SettingRow* r : rows) {
        if (r->id == UI::SettingId::ThreeDConversion) {
            shown = r;
        }
    }
    CHECK(shown && shown->label == "Stereoscopic 3D");
    CHECK(shown && shown->options.size() == 2 && shown->options[1].label == "On" &&
          shown->options[1].value == Keys::kThreeDGeometry);
    CHECK(shown && UI::GetOptions(*shown, st).size() == 2);
    st.three_d.zbuffer = true;
    rows = UI::GetRows(UI::MenuSection::Display, st);
    for (const UI::SettingRow* r : rows) {
        if (r->id == UI::SettingId::ThreeDConversion) {
            CHECK(r->label == "3D Conversion");
        }
    }
    s.Attach(StereoScreen::CoreAccess{});
}

void ZBufferSink() {
    g_name = "Z-Buffer sink";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    StereoScreen s(store, kDq8, "PS2");
    ZBufferSettings got;
    int calls = 0;
    s.SetZBufferSink([&](const ZBufferSettings& z) {
        got = z;
        calls++;
    });
    CHECK(calls == 1 && !got.on && got.depth_pct == 50);
    UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDZBuffer,
                     UI::Scope::PerGame, kDq8);
    CHECK(got.on);
    UI::WriteSetting(store, UI::SettingId::HudDepth, 40, UI::Scope::PerGame, kDq8);
    UI::WriteSetting(store, UI::SettingId::DominantEye, Keys::kDominantLeft, UI::Scope::Global,
                     kDq8);
    UI::WriteSetting(store, UI::SettingId::WindowParallax, 1, UI::Scope::PerGame, kDq8);
    CHECK(got.hud_depth == 40 && got.parallax &&
          got.dominant == DepthShift::DominantEye::Left);
    UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDGeometry,
                     UI::Scope::PerGame, kDq8);
    CHECK(!got.on);
}

void Separation() {
    g_name = "separation limit";
    // No headset (1): 3D Depth x 2.
    CHECK(GeometrySeparation(50, 0, 1.0f) == 100);
    CHECK(GeometrySeparation(100, 0, 1.0f) == 200);
    CHECK(GeometrySeparation(0, 0, 0.05f) == 0);
    // 64 mm on a 1.33 m screen: 4.8% apart at most, 2.4% each: 218% -> 200.
    CHECK(GeometrySeparation(100, 0, 0.064f / 1.333f) == 200);
    // On a 4 m screen: 1.6% apart, 0.8% each: 72% -> 70.
    CHECK(GeometrySeparation(100, 0, 0.064f / 4.0f) == 70);
    // Convergence +100 takes 1.5% of each eye's room.
    CHECK(GeometrySeparation(100, 100, 0.064f / 1.333f) == 80);
    CHECK(GeometrySeparation(100, -100, 0.064f / 4.0f) == 70);
}

} // namespace

int main() {
    DefaultOff();
    OldSwitchRead();
    ConsolesOptions();
    ToggleAndBack();
    CoreWithoutStereo();
    CapsAndRows();
    ZBufferSink();
    Separation();
    std::printf("%s\n", g_failed ? "FAILED" : "all passed");
    return g_failed ? 1 : 0;
}
