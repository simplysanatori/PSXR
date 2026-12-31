// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// StereoScreen (host3d): 3D Depth 50 by default (3D on, owner 2026-12-09; 0 is plain 2D), Geometry 3D's switch and Display's
// Immersive still read, the start options per console, 3D Depth as the switch where the core has
// one kind, the chord on Immersive Mode, the menu's writes reaching the core, a core with no 3D
// left alone, the read-backs (has_3d, immersive_ok) in Caps and in the options, Z-Buffer 3D's
// settings to the sink, the 3D rows' order, locks and choices. PSXR next-scale: World Scale's option,
// caps, locks and ease.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "vr/menu/menu_settings.h"
#include "vr/menu/menu_settings_3d.h"
#include "vr/settings_keys.h"
#include "vr/stereo/eye_convergence.h"
#include "vr/stereo/immersive_resolution.h"
#include "vr/stereo/stereo_screen.h"
#include "vr/stereo/texture_filter.h"
#include "vr/stereo/immersive_window.h"
#include "vr/stereo/lens_scale.h"
#include "vr/stereo/world_scale.h"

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
        c.options["psxr_layers"] = {"disabled", "enabled"};
        return c;
    }
    static FakeCore Ps2() {
        FakeCore c;
        c.options["armsx2_stereo"] = {"disabled", "enabled"};
        return c;
    }
    /// PS2 since ps2-depth: Geometry 3D's tuning and psxr_depth (pcsx2-libretro/Main.cpp).
    static FakeCore Ps2Depth() {
        FakeCore c = Ps2();
        c.options["armsx2_stereo_separation"] = Steps(0, 200);
        c.options["armsx2_stereo_convergence"] = Steps(-100, 100);
        c.options["armsx2_dominant_eye"] = {"both", "left", "right"};
        c.options["psxr_depth"] = {"disabled", "enabled"};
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

void DefaultOn() {
    g_name = "default on";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    StereoScreen s(store, kDq8, "PS2");
    CHECK(s.On()); // 3D Depth 50: Geometry 3D, PS2's one kind
    std::map<std::string, std::string> opts;
    s.AddStartOptions(&opts);
    CHECK(opts[StereoScreen::kPs2Option] == StereoScreen::kOn);
    CHECK(opts[StereoScreen::kDepthOption] == StereoScreen::kOff);
    // The command line's value stays.
    std::map<std::string, std::string> given{{StereoScreen::kPs2Option, StereoScreen::kOn}};
    s.AddStartOptions(&given);
    CHECK(given[StereoScreen::kPs2Option] == StereoScreen::kOn);
    // The rows of a 3D game: Stereoscopic 3D, 3D Conversion, 3D Depth right under it (0: Off) and
    // the rest in Azahar's order; of a 2D one: its layers' rows, none of those.
    UI::SettingState st;
    st.three_d.known = true;
    std::vector<const UI::SettingRow*> rows = UI::GetRows(UI::MenuSection::Display, st);
    const std::vector<UI::SettingId> three_d{
        UI::SettingId::ThreeDHeader, UI::SettingId::ThreeDConversion, UI::SettingId::ThreeDDepth,
        UI::SettingId::WindowParallax, UI::SettingId::HudDepth, UI::SettingId::Convergence,
        UI::SettingId::ThreeDFov, UI::SettingId::DominantEye};
    CHECK(rows.size() > three_d.size() && rows[0]->kind == UI::RowKind::Header &&
          rows[0]->label == "Stereoscopic 3D");
    for (size_t i = 0; i < three_d.size() && i < rows.size(); i++) {
        CHECK(rows[i]->id == three_d[i]);
    }
    const auto has = [&](UI::SettingId id) {
        return std::any_of(rows.begin(), rows.end(), [id](const auto* r) { return r->id == id; });
    };
    CHECK(!has(UI::SettingId::LayerSeparation) && !has(UI::SettingId::StereoStyle));
    st.three_d.has_3d = false;
    st.layers_ok = true;
    st.Set(UI::SettingId::LayerSeparation, 6);
    rows = UI::GetRows(UI::MenuSection::Display, st);
    CHECK(rows.size() > 4 && rows[1]->id == UI::SettingId::LayerSeparation &&
          rows[2]->id == UI::SettingId::StereoStyle && rows[3]->id == UI::SettingId::LayerDominantEye);
    for (size_t i = 1; i < three_d.size(); i++) {
        CHECK(!has(three_d[i]));
    }
    const UI::SettingRow& depth = UI::GetSettingRow(UI::SettingId::ThreeDDepth);
    CHECK(depth.default_value == 50.0 && UI::FormatValue(depth, 0.0) == "Off" &&
          UI::FormatValue(depth, 50.0) == "50%");
    const UI::SettingRow& row = UI::GetSettingRow(UI::SettingId::ThreeDConversion);
    CHECK(row.key == Keys::kThreeDConversion);
    CHECK(row.consoles == UI::Consoles::All);
    CHECK(row.scope == UI::Scope::PerGame);
    CHECK(row.options.size() == 3 && row.options[1].label == "Z-Buffer 3D" &&
          row.options[2].label == "Geometry 3D");
    CHECK(row.default_value == Keys::kThreeDGeometry);
    // Immersive Mode heads its own section: Off / On.
    const UI::SettingRow& imm = UI::GetSettingRow(UI::SettingId::ImmersiveMode);
    CHECK(imm.section == UI::MenuSection::Immersive && imm.options.size() == 2 &&
          imm.options[1].label == "On");
    CHECK(UI::SectionName(UI::MenuSection::Immersive) == std::string("Immersive"));
}

void OldSwitchRead() {
    g_name = "old switch read";
    {
        // --vr-set VR/geometry_3d=true (vr-stereo's runs): Geometry 3D for every game.
        MemorySettingsStore store;
        UI::SetDefaults(store);
        store.Set(Keys::kGeometry3D, true);
        StereoScreen s(store, kDq8, "PS2");
        CHECK(s.Chosen() == StereoScreen::Mode::Geometry);
        std::map<std::string, std::string> opts;
        s.AddStartOptions(&opts);
        CHECK(opts[StereoScreen::kPs2Option] == StereoScreen::kOn);
        // Moved over once: 3D Depth on, Geometry 3D; the old switch off.
        CHECK(store.GetInt(Keys::kThreeDDepth, 0) == Keys::kThreeDDepthOn);
        CHECK(store.GetInt(Keys::kThreeDConversion, 0) == Keys::kThreeDGeometry);
        CHECK(!store.GetBool(Keys::kGeometry3D, true));
    }
    {
        // A game's own switch, on and off.
        MemorySettingsStore store;
        UI::SetDefaults(store);
        store.Set(UI::PerGameKey(Keys::kGeometry3D, kDq8), true);
        store.Set(UI::PerGameKey(Keys::kGeometry3D, "other"), false);
        StereoScreen s(store, kDq8, "PS2");
        CHECK(s.Chosen() == StereoScreen::Mode::Geometry);
        CHECK(store.GetInt(UI::PerGameKey(Keys::kThreeDDepth, kDq8), 0) == Keys::kThreeDDepthOn);
        StereoScreen o(store, "other", "PS2");
        CHECK(o.Chosen() == StereoScreen::Mode::Off);
        SettingValue v;
        CHECK(!store.Get(UI::PerGameKey(Keys::kGeometry3D, kDq8), &v));
    }
    {
        // Display: Immersive becomes Immersive Mode On.
        MemorySettingsStore store;
        UI::SetDefaults(store);
        store.Set(UI::PerGameKey(Keys::kDisplay, kCrash), static_cast<int64_t>(Keys::kDisplayImmersive));
        store.Set(Keys::kDisplay, static_cast<int64_t>(Keys::kDisplayImmersive));
        StereoScreen s(store, kCrash, "PS1");
        CHECK(store.GetBool(UI::PerGameKey(Keys::kImmersiveMode, kCrash), false));
        CHECK(!store.GetBool(Keys::kImmersiveMode, false)); // never a value for every game
        CHECK(store.GetInt(Keys::kDisplay, -1) == Keys::kDisplayStereoScreen);
    }
}

void ConsolesOptions() {
    g_name = "options per console";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    store.Set(Keys::kThreeDDepth, int64_t{0}); // from plain 2D (the default is 50)
    {
        FakeCore core = FakeCore::Ps1();
        StereoScreen s(store, kCrash, "PS1");
        s.Attach(core.Access());
        CHECK(core.values["psxr_ps1_stereo"] == "disabled");
        // 3D Depth up: Geometry 3D (3D Conversion's default where the core has both).
        UI::WriteSetting(store, UI::SettingId::ThreeDDepth, 50, UI::Scope::PerGame, kCrash);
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
        // 3D Depth Off: plain 2D whatever 3D Conversion says.
        UI::WriteSetting(store, UI::SettingId::ThreeDDepth, 0, UI::Scope::PerGame, kCrash);
        CHECK(core.values["psxr_ps1_stereo"] == "disabled");
        CHECK(core.values["psxr_depth"] == "disabled");
        UI::WriteSetting(store, UI::SettingId::ThreeDDepth, 50, UI::Scope::PerGame, kCrash);
        // Immersive Mode: only once the core says the game has it.
        UI::WriteSetting(store, UI::SettingId::ImmersiveMode, 1, UI::Scope::PerGame, kCrash);
        CHECK(core.values["psxr_ps1_immersive"] == "disabled");
        CHECK(!core.hmd);
        core.read_back["psxr_ps1_immersive_ok"] = "true";
        s.Poll();
        CHECK(core.values["psxr_ps1_immersive"] == "enabled");
        CHECK(core.values["psxr_ps1_stereo"] == "geometry"); // a picture an eye, also with Z-Buffer 3D chosen
        CHECK(core.values["psxr_depth"] == "disabled");
        CHECK(core.hmd);
        core.read_back["psxr_ps1_immersive_ok"] = "false";
        s.Poll();
        CHECK(core.values["psxr_ps1_immersive"] == "disabled");
        CHECK(core.values["psxr_ps1_stereo"] == "zbuffer");
        s.Attach(StereoScreen::CoreAccess{});
    }
    {
        // PSP: both kinds since psxr/psp-depth (PPSSPP sends its depth): 3D Conversion picks.
        FakeCore core = FakeCore::Psp();
        StereoScreen s(store, "NPUH10125", "PSP");
        s.Attach(core.Access());
        CHECK(core.values["psxr_psp_vr"] == "disabled");
        CHECK(s.Caps().geometry && s.Caps().zbuffer);
        UI::WriteSetting(store, UI::SettingId::ThreeDDepth, 50, UI::Scope::PerGame, "NPUH10125");
        CHECK(core.values["psxr_psp_vr"] == "stereo"); // Geometry 3D, the default
        UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDZBuffer,
                         UI::Scope::PerGame, "NPUH10125");
        CHECK(core.values["psxr_psp_vr"] == "disabled");
        CHECK(core.values["psxr_depth"] == "enabled");
        UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDGeometry,
                         UI::Scope::PerGame, "NPUH10125");
        CHECK(core.values["psxr_psp_vr"] == "stereo");
        UI::WriteSetting(store, UI::SettingId::Convergence, 40, UI::Scope::PerGame, "NPUH10125");
        CHECK(core.values["psxr_psp_stereo_convergence"] == "40");
        core.read_back["psxr_psp_immersive_ok"] = "true";
        UI::WriteSetting(store, UI::SettingId::ImmersiveMode, 1, UI::Scope::PerGame, "NPUH10125");
        CHECK(core.values["psxr_psp_vr"] == "immersive");
        s.Attach(StereoScreen::CoreAccess{});
    }
    {
        // PS2 without psxr_depth (an older core): Geometry 3D only too.
        FakeCore core = FakeCore::Ps2();
        StereoScreen s(store, kDq8, "PS2");
        s.Attach(core.Access());
        CHECK(core.values["armsx2_stereo"] == "disabled");
        UI::WriteSetting(store, UI::SettingId::ThreeDDepth, 50, UI::Scope::PerGame, kDq8);
        CHECK(core.values["armsx2_stereo"] == "enabled");
        // psxr/ps2-immersive: armsx2_immersive, only once the core says the game has a camera profile.
        core.options["armsx2_immersive"] = {"disabled", "enabled"};
        s.Attach(core.Access());
        CHECK(s.Caps().immersive && !s.Caps().immersive_ok);
        UI::WriteSetting(store, UI::SettingId::ImmersiveMode, 1, UI::Scope::PerGame, kDq8);
        CHECK(core.values["armsx2_immersive"] == "disabled");
        CHECK(core.values["armsx2_stereo"] == "enabled");
        core.read_back["armsx2_immersive_ok"] = "true";
        s.Poll();
        CHECK(core.values["armsx2_immersive"] == "enabled");
        CHECK(core.values["armsx2_stereo"] == "disabled"); // the world's scale isn't known: one picture
        core.read_back["armsx2_immersive_3d"] = "true";
        s.Poll();
        CHECK(core.values["armsx2_stereo"] == "enabled"); // each eye from its own place
        CHECK(core.hmd);
        CHECK(s.Toggle() == StereoScreen::Result::Off);
        CHECK(core.values["armsx2_immersive"] == "disabled");
        s.Attach(StereoScreen::CoreAccess{});
    }
    {
        // PS2 with psxr_depth (ps2-depth): both kinds, 3D Conversion picks.
        FakeCore core = FakeCore::Ps2Depth();
        StereoScreen s(store, "SLUS-21207", "PS2");
        s.Attach(core.Access());
        CHECK(s.Caps().geometry && s.Caps().zbuffer);
        UI::WriteSetting(store, UI::SettingId::ThreeDDepth, 50, UI::Scope::PerGame, "SLUS-21207");
        UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDZBuffer, UI::Scope::PerGame,
                         "SLUS-21207");
        CHECK(s.Chosen() == StereoScreen::Mode::ZBuffer);
        CHECK(core.values["armsx2_stereo"] == "disabled");
        CHECK(core.values["psxr_depth"] == "enabled");
        UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDGeometry, UI::Scope::PerGame,
                         "SLUS-21207");
        CHECK(core.values["armsx2_stereo"] == "enabled");
        CHECK(core.values["psxr_depth"] == "disabled");
        s.Attach(StereoScreen::CoreAccess{});
    }
}

void ToggleImmersive() {
    g_name = "toggle Immersive";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    StereoScreen s(store, kCrash, "PS1");
    CHECK(s.Toggle() == StereoScreen::Result::NoCore);
    FakeCore core = FakeCore::Ps1();
    core.read_back["psxr_ps1_immersive_ok"] = "true";
    s.Attach(core.Access());
    CHECK(s.Toggle() == StereoScreen::Result::On);
    CHECK(store.GetBool(UI::PerGameKey(Keys::kImmersiveMode, kCrash), false));
    CHECK(!store.GetBool(Keys::kImmersiveMode, false)); // the global one stays Off
    CHECK(core.values["psxr_ps1_immersive"] == "enabled");
    CHECK(s.Toggle() == StereoScreen::Result::Off);
    CHECK(core.values["psxr_ps1_immersive"] == "disabled");
    // The 3D is never touched by it.
    CHECK(store.GetInt(UI::PerGameKey(Keys::kThreeDDepth, kCrash), -1) == -1);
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
    SettingValue v;
    CHECK(!store.Get(UI::PerGameKey(Keys::kImmersiveMode, kCrash), &v));
    // A PS2 core without armsx2_immersive: the chord writes nothing.
    FakeCore ps2 = FakeCore::Ps2();
    StereoScreen p(store, kDq8, "PS2");
    p.Attach(ps2.Access());
    CHECK(p.Toggle() == StereoScreen::Result::NoStereo);
    CHECK(!store.Get(UI::PerGameKey(Keys::kImmersiveMode, kDq8), &v));
    p.Attach(StereoScreen::CoreAccess{});
    s.Attach(StereoScreen::CoreAccess{});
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
    CHECK(c.known && c.geometry && c.zbuffer && c.has_3d && c.immersive && !c.immersive_ok);
    CHECK(c.geometry_hud_depth && c.geometry_fov && !c.geometry_dominant_eye);
    CHECK(!c.geometry_parallax);
    core.options["psxr_ps1_window_parallax"] = {"disabled", "enabled"};
    CHECK(s.Caps().geometry_parallax);
    core.read_back["psxr_ps1_has_3d"] = "false";
    CHECK(!s.Caps().has_3d);
    // A 2D game gets no core 3D at 3D Depth 50 (the default): its layers have the Diorama.
    CHECK(s.Chosen() == StereoScreen::Mode::Off);
    s.Poll();
    CHECK(core.values["psxr_ps1_stereo"] == "disabled" && core.values["psxr_depth"] == "disabled");
    core.read_back["psxr_ps1_has_3d"] = "true";
    core.read_back["psxr_ps1_known_3d"] = "true"; // for good: the next time too
    CHECK(s.Chosen() != StereoScreen::Mode::Off);
    s.Poll();
    // A video or a title screen: nothing is drawn in 3D, the menu keeps the game's 3D rows, now
    // and the next time it is played. Another game's aren't touched.
    core.read_back["psxr_ps1_has_3d"] = "false";
    CHECK(s.Chosen() == StereoScreen::Mode::Off);
    CHECK(s.Caps().has_3d);
    {
        StereoScreen again(store, kCrash, "PS1");
        again.Attach(core.Access());
        CHECK(again.Caps().has_3d);
        again.Attach(StereoScreen::CoreAccess{});
        StereoScreen other(store, "SLUS-00067", "PS1");
        other.Attach(core.Access());
        CHECK(!other.Caps().has_3d);
        other.Attach(StereoScreen::CoreAccess{});
        // PS2 has no layers for a Diorama: its rows stay from the start.
        FakeCore ps2 = FakeCore::Ps2Depth();
        ps2.read_back["armsx2_has_3d"] = "false";
        StereoScreen dq8(store, kDq8, "PS2");
        dq8.Attach(ps2.Access());
        CHECK(dq8.Caps().has_3d);
        CHECK(dq8.Chosen() == StereoScreen::Mode::Off);
        dq8.Attach(StereoScreen::CoreAccess{});
    }

    UI::SettingState st;
    st.has_game = true;
    st.scope = UI::Scope::PerGame;
    st.console = UI::Console::PS1;
    st.three_d = c;
    const auto lock = [&](UI::SettingId id) { return UI::GetLock(UI::GetSettingRow(id), st); };
    const UI::SettingRow& conv = UI::GetSettingRow(UI::SettingId::ThreeDConversion);
    st.three_d.has_3d = false; // a 2D game: only Off
    CHECK(UI::GetOptions(conv, st).size() == 1);
    st.three_d.has_3d = true;
    CHECK(UI::GetOptions(conv, st).size() == 3);
    // 3D Depth Off: every 3D row says why it's locked; 3D Depth itself isn't.
    CHECK(lock(UI::SettingId::ThreeDDepth) == UI::Lock::None);
    CHECK(lock(UI::SettingId::ThreeDConversion) == UI::Lock::No3D);
    CHECK(lock(UI::SettingId::HudDepth) == UI::Lock::No3D);
    CHECK(lock(UI::SettingId::WindowParallax) == UI::Lock::No3D);
    st.Set(UI::SettingId::ThreeDDepth, 50);
    // Z-Buffer 3D: all but 3D Field of View.
    st.Set(UI::SettingId::ThreeDConversion, Keys::kThreeDZBuffer);
    CHECK(UI::ThreeDKind(st) == Keys::kThreeDZBuffer);
    CHECK(lock(UI::SettingId::HudDepth) == UI::Lock::None);
    CHECK(lock(UI::SettingId::WindowParallax) == UI::Lock::None);
    CHECK(lock(UI::SettingId::ThreeDFov) == UI::Lock::Not3DMode);
    // Geometry 3D: what the core has (this PS1: no Dominant Eye).
    st.Set(UI::SettingId::ThreeDConversion, Keys::kThreeDGeometry);
    CHECK(lock(UI::SettingId::ThreeDFov) == UI::Lock::None);
    CHECK(lock(UI::SettingId::DominantEye) == UI::Lock::Not3DMode);
    st.three_d.geometry_parallax = false; // a core from before it
    CHECK(lock(UI::SettingId::WindowParallax) == UI::Lock::Not3DMode);
    st.three_d.geometry_parallax = true;
    CHECK(lock(UI::SettingId::WindowParallax) == UI::Lock::None);
    CHECK(!UI::ExplainLock(UI::Lock::No3D).empty());
    // 3D Conversion Off: the rows under it say what to turn on; 3D Depth isn't locked (it turns it on).
    st.Set(UI::SettingId::ThreeDConversion, Keys::kThreeDOff);
    CHECK(lock(UI::SettingId::HudDepth) == UI::Lock::ConversionOff);
    CHECK(lock(UI::SettingId::ThreeDFov) == UI::Lock::ConversionOff);
    CHECK(lock(UI::SettingId::ThreeDDepth) == UI::Lock::None);
    CHECK(!UI::ExplainLock(UI::Lock::ConversionOff).empty());
    st.Set(UI::SettingId::ThreeDConversion, Keys::kThreeDGeometry);
    // One kind only (a PS2 core without psxr_depth): no 3D Conversion row, 3D Depth is the switch.
    const auto has_conversion = [&] {
        for (const UI::SettingRow* r : UI::GetRows(UI::MenuSection::Display, st)) {
            if (r->id == UI::SettingId::ThreeDConversion) {
                return true;
            }
        }
        return false;
    };
    CHECK(has_conversion());
    st.three_d.zbuffer = false;
    CHECK(!has_conversion());
    st.Set(UI::SettingId::ThreeDConversion, Keys::kThreeDOff);
    CHECK(UI::ThreeDKind(st) == Keys::kThreeDGeometry);
    // Immersive Mode: locked while the core says the game has none, with Display's old reason.
    CHECK(lock(UI::SettingId::ImmersiveMode) == UI::Lock::NoImmersive);
    st.three_d.immersive_ok = true;
    CHECK(lock(UI::SettingId::ImmersiveMode) == UI::Lock::None);
    st.three_d.known = false; // no game: not locked
    st.three_d.immersive_ok = false;
    CHECK(lock(UI::SettingId::ImmersiveMode) == UI::Lock::None);
    s.Attach(StereoScreen::CoreAccess{});
}

// 3D Depth above 0 with 3D Conversion Off turns the conversion on: the kind it had, else the default.
void DepthTurnsConversionOn() {
    g_name = "3D Depth turns 3D Conversion on";
    using UI::Scope;
    using UI::SettingId;
    MemorySettingsStore store;
    UI::SetDefaults(store);
    const auto write = [&](SettingId id, int v, Scope scope, const std::string& game) {
        UI::WriteSetting(store, id, v, scope, game);
    };
    const auto kind = [&](const std::string& game) {
        return static_cast<int>(IntFor(store, game, Keys::kThreeDConversion, -1));
    };
    // Off before there was a kind to keep (the owner's inis): the default.
    store.Set(UI::PerGameKey(Keys::kThreeDConversion, kDq8), int64_t{0});
    write(SettingId::ThreeDDepth, 60, Scope::PerGame, kDq8);
    CHECK(kind(kDq8) == Keys::kThreeDConversionDefault);
    CHECK(kind("") == Keys::kThreeDConversionDefault);
    // The game's last kind.
    write(SettingId::ThreeDConversion, Keys::kThreeDZBuffer, Scope::PerGame, kDq8);
    write(SettingId::ThreeDConversion, Keys::kThreeDOff, Scope::PerGame, kDq8);
    write(SettingId::ThreeDDepth, 0, Scope::PerGame, kDq8);
    CHECK(kind(kDq8) == Keys::kThreeDOff); // 0 turns nothing on
    write(SettingId::HudDepth, 10, Scope::PerGame, kDq8);
    CHECK(kind(kDq8) == Keys::kThreeDOff);
    write(SettingId::ThreeDDepth, 5, Scope::PerGame, kDq8);
    CHECK(kind(kDq8) == Keys::kThreeDZBuffer);
    CHECK(kind(kCrash) == Keys::kThreeDConversionDefault); // no other game's
    write(SettingId::ThreeDConversion, Keys::kThreeDGeometry, Scope::PerGame, kDq8);
    write(SettingId::ThreeDConversion, Keys::kThreeDOff, Scope::PerGame, kDq8);
    write(SettingId::ThreeDDepth, 50, Scope::PerGame, kDq8);
    CHECK(kind(kDq8) == Keys::kThreeDGeometry);
    // Off for every game: the game's 3D Depth turns the game's on, the global one the global.
    write(SettingId::ThreeDConversion, Keys::kThreeDZBuffer, Scope::Global, "");
    write(SettingId::ThreeDConversion, Keys::kThreeDOff, Scope::Global, "");
    write(SettingId::ThreeDDepth, 30, Scope::PerGame, kCrash);
    CHECK(kind(kCrash) == Keys::kThreeDZBuffer && kind("") == Keys::kThreeDOff);
    write(SettingId::ThreeDDepth, 30, Scope::Global, kCrash);
    CHECK(kind("") == Keys::kThreeDZBuffer);
    // The global 3D Depth moves a game that has no depth of its own, whose own conversion is Off.
    store.Erase(UI::PerGameKey(Keys::kThreeDDepth, kCrash));
    write(SettingId::ThreeDConversion, Keys::kThreeDOff, Scope::PerGame, kCrash);
    write(SettingId::ThreeDDepth, 40, Scope::Global, kCrash);
    CHECK(kind(kCrash) == Keys::kThreeDZBuffer);
}

// What made a game 3D for good before counted a 2D game's few 3D pieces: dropped. The core taking its
// word back (a 2D game's scene in 3D) counts too, on the PS1; a game it knows as 3D stays one, and the
// core is told so. Game Type goes over all of it.
void GameIs3D() {
    g_name = "game is 3D";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    const std::string game = "SLUS-00067";
    const std::string key = UI::PerGameKey(Keys::kSeen3D, game);
    store.Set(UI::PerGameKey(Keys::kSeen3DOld, game), true);
    FakeCore core;
    core.options[StereoScreen::kPs1Option] = {"disabled", "geometry"};
    core.options["psxr_layers"] = {"disabled", "enabled"};
    core.options["psxr_ps1_game_type"] = {"auto", "2d", "3d"};
    core.read_back["psxr_ps1_has_3d"] = "false";
    core.read_back["psxr_ps1_known_3d"] = "false";
    StereoScreen s(store, game, "PS1");
    SettingValue v;
    CHECK(!store.Get(UI::PerGameKey(Keys::kSeen3DOld, game), &v));
    s.Attach(core.Access());
    s.Poll();
    CHECK(!s.Caps().has_3d && !store.GetBool(key, false));
    CHECK(core.values["psxr_ps1_game_type"] == "auto");
    core.read_back["psxr_ps1_has_3d"] = "true";
    s.Poll();
    CHECK(s.Caps().has_3d && !store.GetBool(key, false));
    core.read_back["psxr_ps1_has_3d"] = "false";
    s.Poll();
    CHECK(!s.Caps().has_3d && !store.GetBool(key, false));

    // Game Type 3D and 2D: the core, the 3D and the rows at once, whatever the core says.
    const auto type = [&](int t) {
        UI::WriteSetting(store, UI::SettingId::GameType, t, UI::Scope::PerGame, game);
    };
    type(Keys::kGameType3D);
    CHECK(core.values["psxr_ps1_game_type"] == "3d" && core.values[StereoScreen::kPs1Option] == "geometry");
    CHECK(s.Caps().has_3d && s.Chosen() == StereoScreen::Mode::Geometry);
    core.read_back["psxr_ps1_has_3d"] = "true";
    core.read_back["psxr_ps1_immersive_ok"] = "true";
    CHECK(s.Caps().immersive_ok);
    type(Keys::kGameType2D);
    CHECK(core.values["psxr_ps1_game_type"] == "2d" && core.values[StereoScreen::kPs1Option] == "disabled");
    CHECK(!s.Caps().has_3d && !s.Caps().immersive_ok && s.Chosen() == StereoScreen::Mode::Off);
    type(Keys::kGameTypeAuto);
    CHECK(core.values["psxr_ps1_game_type"] == "auto" && s.Caps().has_3d);

    core.read_back["psxr_ps1_known_3d"] = "true";
    s.Poll();
    CHECK(s.Caps().has_3d && store.GetBool(key, false));
    CHECK(core.values["psxr_ps1_game_type"] == "3d");
    core.read_back["psxr_ps1_has_3d"] = "false";
    s.Poll();
    CHECK(s.Caps().has_3d);
    type(Keys::kGameType2D); // known as 3D, and the player wants its layers
    CHECK(!s.Caps().has_3d && core.values["psxr_ps1_game_type"] == "2d");
    s.Attach(StereoScreen::CoreAccess{});

    // The game's own only: the global scope writes the game's too, another game stays on Auto.
    UI::WriteSetting(store, UI::SettingId::GameType, Keys::kGameType3D, UI::Scope::Global, game);
    CHECK(GameTypeOf(store, game) == Keys::kGameType3D && store.GetInt(Keys::kGameType, 0) == 0);
    CHECK(GameTypeOf(store, "SLUS-00594") == Keys::kGameTypeAuto && GameTypeOf(store, "") == Keys::kGameTypeAuto);
}

void ZBufferSink() {
    g_name = "Z-Buffer sink";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    store.Set(Keys::kThreeDDepth, int64_t{0}); // from plain 2D (the default is 50)
    StereoScreen s(store, kDq8, "PS2");
    ZBufferSettings got;
    int calls = 0;
    s.SetZBufferSink([&](const ZBufferSettings& z) {
        got = z;
        calls++;
    });
    CHECK(calls == 1 && !got.on && got.depth_pct == 0);
    UI::WriteSetting(store, UI::SettingId::ThreeDConversion, Keys::kThreeDZBuffer,
                     UI::Scope::PerGame, kDq8);
    CHECK(!got.on); // 3D Depth Off
    UI::WriteSetting(store, UI::SettingId::ThreeDDepth, 50, UI::Scope::PerGame, kDq8);
    CHECK(got.on && got.depth_pct == 50);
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

// Immersive is off in a new data folder on every console, and stays off whatever else is set: each
// row's every value, for all games and for this one (a preset, Optimize and a profile write rows).
void ImmersiveStaysOff() {
    g_name = "Immersive stays off";
    for (const auto& [game, console] : {std::pair<std::string, std::string>{kCrash, "PS1"},
                                        {kDq8, "PS2"}, {"NPUH10125", "PSP"}}) {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        StereoScreen s(store, game, console);
        FakeCore core = console == "PS1" ? FakeCore::Ps1() : console == "PSP" ? FakeCore::Psp() : FakeCore::Ps2Depth();
        for (const char* key : {"psxr_ps1_immersive_ok", "psxr_psp_immersive_ok", "armsx2_immersive_ok"}) {
            core.read_back[key] = "true"; // the core has it
        }
        s.Attach(core.Access());
        s.Poll();
        CHECK(!ImmersiveModeOn(store, game));
        int written = 0;
        for (const UI::SettingRow& row : UI::GetSettingRows()) {
            if (row.id == UI::SettingId::ImmersiveMode) {
                continue;
            }
            for (const double value : {0.0, 1.0, 2.0, 3.0, 50.0, 100.0}) {
                UI::WriteSetting(store, row.id, value, UI::Scope::Global, game);
                UI::WriteSetting(store, row.id, value, UI::Scope::PerGame, game);
                s.Poll();
                written++;
                if (ImmersiveModeOn(store, game)) {
                    std::printf("%s: row %s turned Immersive on\n", console.c_str(), row.key.c_str());
                    CHECK(false);
                    return;
                }
            }
        }
        CHECK(written > 100);
        store.Set(Keys::kImmersiveMode, true); // a value for every game (an older build's)
        CHECK(!ImmersiveModeOn(store, game));
        StereoScreen again(store, game, console);
        CHECK(!ImmersiveModeOn(store, game));
        s.Attach(StereoScreen::CoreAccess{});
    }
}

// PSXR picture: Internal Resolution per console, two steps more in Immersive (Azahar VR's
// AdjustResolution: capped at 8x, never under the setting; none on Android), back when it stops,
// Dynamic Resolution's drop never under the setting.
void InternalResolution() {
    g_name = "Internal Resolution and Immersive";
    CHECK(ImmersiveResolution(1, false, false) == 1);
    CHECK(ImmersiveResolution(1, true, false) == 3);
    CHECK(ImmersiveResolution(4, true, false) == 6);
    CHECK(ImmersiveResolution(7, true, false) == 8);  // capped at 8x
    CHECK(ImmersiveResolution(8, true, false) == 8);
    CHECK(ImmersiveResolution(12, true, false) == 12); // never under the setting
    CHECK(ImmersiveResolution(3, true, true) == 3);    // Azahar's Quest build: no steps
    CHECK(InternalResolutionOption("PSP", 3).second == "1440x816");
    CHECK(InternalResolutionOption("PS2", 2).second == "2x");
    CHECK(InternalResolutionOption("PS1", 4).first == "psxr_ps1_resolution_scale");

    // PSP: the default 3x, 5x in Immersive, the game's own value over the global one.
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        const std::string ff3 = "NPUH10125";
        StereoScreen s(store, ff3, "PSP");
        FakeCore core = FakeCore::Psp();
        core.options["ppsspp_internal_resolution"] = {"480x272", "960x544", "1440x816",
                                                      "1920x1088", "2400x1360", "2880x1632"};
        std::map<std::string, std::string> start;
        s.AddStartOptions(&start);
        CHECK(start["ppsspp_internal_resolution"] == "1440x816");
        s.Attach(core.Access());
        CHECK(core.values["ppsspp_internal_resolution"] == "1440x816");
        store.Set(UI::PerGameKey(Keys::kImmersiveMode, ff3), true);
        // Immersive Mode on but the core hasn't said the game has it: as it was.
        CHECK(core.values["ppsspp_internal_resolution"] == "1440x816");
        core.read_back["psxr_psp_immersive_ok"] = "true";
        s.Poll();
        CHECK(core.values["psxr_psp_vr"] == "immersive");
        CHECK(core.values["ppsspp_internal_resolution"] == "2400x1360");
        store.Set(UI::PerGameKey(Keys::kInternalResolutionPsp, ff3), static_cast<int64_t>(1));
        CHECK(core.values["ppsspp_internal_resolution"] == "1440x816"); // 1x + 2
        store.Set(UI::PerGameKey(Keys::kImmersiveMode, ff3), false);
        CHECK(core.values["psxr_psp_vr"] != "immersive");
        CHECK(core.values["ppsspp_internal_resolution"] == "480x272"); // back to the setting
        s.Attach(StereoScreen::CoreAccess{});
    }
    // PS1: the global value, Dynamic Resolution's drop only takes Immersive's steps off.
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        StereoScreen s(store, kCrash, "PS1");
        FakeCore core = FakeCore::Ps1();
        core.options["psxr_ps1_resolution_scale"] = Steps(1, 1); // listed: the option exists
        core.read_back["psxr_ps1_immersive_ok"] = "true";
        int drop = 0;
        std::vector<int> took;
        s.SetResolutionDrop([&drop] { return drop; }, [&took](int scale) { took.push_back(scale); });
        s.Attach(core.Access());
        CHECK(core.values["psxr_ps1_resolution_scale"] == "4");
        store.Set(Keys::kInternalResolutionPs1, static_cast<int64_t>(2));
        CHECK(core.values["psxr_ps1_resolution_scale"] == "2");
        CHECK(s.Toggle() == StereoScreen::Result::On);
        CHECK(core.values["psxr_ps1_resolution_scale"] == "4");
        drop = 1;
        s.ResolutionDropChanged();
        CHECK(core.values["psxr_ps1_resolution_scale"] == "3");
        drop = 5;
        s.ResolutionDropChanged();
        CHECK(core.values["psxr_ps1_resolution_scale"] == "1"); // the floor is 1x
        CHECK(s.ResolutionScale(true) == 1);
        CHECK(took.size() >= 4 && took.back() == 1);
        s.Attach(StereoScreen::CoreAccess{});
    }
    // PS2 (pcsx2-qt's native GS takes armsx2_upscale): 2x, 4x in Immersive.
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        StereoScreen s(store, kDq8, "PS2");
        FakeCore core = FakeCore::Ps2Depth();
        core.options["armsx2_immersive"] = {"disabled", "enabled"};
        core.options["armsx2_upscale"] = {"1x", "2x", "3x", "4x", "5x", "6x", "7x", "8x"};
        core.read_back["armsx2_immersive_ok"] = "true";
        s.Attach(core.Access());
        CHECK(core.values["armsx2_upscale"] == "2x");
        CHECK(s.Toggle() == StereoScreen::Result::On);
        CHECK(core.values["armsx2_upscale"] == "4x");
        CHECK(s.Toggle() == StereoScreen::Result::Off);
        CHECK(core.values["armsx2_upscale"] == "2x");
        s.Attach(StereoScreen::CoreAccess{});
    }
}

// PSXR next-scale: World Scale (Azahar VR's): the core option per game else global, the caps from the
// core's options and its Immersive read-back, the row's locks, and the ease the cores read.
void WorldScaleRow() {
    g_name = "World Scale";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    CHECK(store.GetDouble(Keys::kWorldScale, 0.0) == 100.0);
    FakeCore core = FakeCore::Ps1();
    core.options["psxr_ps1_world_scale"] = {"100", "10", "50", "200", "400"};
    core.read_back["psxr_ps1_immersive_ok"] = "true";
    StereoScreen s(store, kCrash, "PS1");
    s.Attach(core.Access());
    CHECK(core.values["psxr_ps1_world_scale"] == "100");
    CHECK(s.Caps().world_scale);
    UI::WriteSetting(store, UI::SettingId::WorldScale, 200, UI::Scope::PerGame, kCrash);
    CHECK(core.values["psxr_ps1_world_scale"] == "200");
    UI::WriteSetting(store, UI::SettingId::WorldScale, 50, UI::Scope::Global, kCrash);
    CHECK(core.values["psxr_ps1_world_scale"] == "200"); // the game's own value wins
    CHECK(WorldScaleOption(store, "SLUS-00000") == "50");  // another game: the global one
    store.Set(UI::PerGameKey(Keys::kWorldScale, kCrash), 87.25); // a grip's value: as it is
    CHECK(WorldScaleOption(store, kCrash) == "87.3");
    store.Set(UI::PerGameKey(Keys::kWorldScale, kCrash), 900.0);
    CHECK(WorldScaleOption(store, kCrash) == "400");
    CHECK(std::abs(WorldScale::Setting(store, kCrash) - 400.0f) < 1e-3f);
    // PS2's Immersive without a measured world (armsx2_immersive_3d false): no World Scale.
    core.read_back["psxr_ps1_immersive_3d"] = "false";
    CHECK(!s.Caps().world_scale);
    core.read_back.erase("psxr_ps1_immersive_3d");
    core.options.erase("psxr_ps1_world_scale");
    s.Attach(core.Access());
    CHECK(!s.Caps().world_scale);
    s.Attach(StereoScreen::CoreAccess{});

    // The row: under Immersive Mode, per game, Azahar's 33 stops.
    const UI::SettingRow& row = UI::GetSettingRow(UI::SettingId::WorldScale);
    CHECK(row.section == UI::MenuSection::Immersive && row.scope == UI::Scope::PerGame);
    CHECK(row.options.size() == 33 && row.options[20].value == 100.0);
    UI::SettingState st;
    st.has_game = true;
    st.scope = UI::Scope::PerGame;
    st.console = UI::Console::PS1;
    st.three_d.known = true;
    st.three_d.immersive = true;
    const auto lock = [&] { return UI::GetLock(row, st); };
    CHECK(lock() == UI::Lock::NoImmersive); // the game has no Immersive
    st.three_d.immersive_ok = true;
    st.three_d.world_scale = false;
    CHECK(lock() == UI::Lock::NoWorldScale);
    st.three_d.world_scale = true;
    CHECK(lock() == UI::Lock::ImmersiveOff);
    st.Set(UI::SettingId::ImmersiveMode, 1);
    CHECK(lock() == UI::Lock::None);
    CHECK(!UI::ExplainLock(UI::Lock::ImmersiveOff).empty() && !UI::ExplainLock(UI::Lock::NoWorldScale).empty());

    // The ease: the first value at once, then Azahar's ratio ramp (ln 4 a second at most).
    WorldScale::Reset();
    CHECK(WorldScale::Now() == 0.0f);
    const int64_t ms = 1000000;
    CHECK(std::abs(WorldScale::Ease(100.0f, 1000 * ms) - 100.0f) < 1e-3f);
    float v = WorldScale::Ease(200.0f, 1011 * ms);
    CHECK(v > 100.0f && v < 102.0f); // 11 ms: at most 4^0.011
    for (int64_t t = 1022; t <= 3000; t += 11) {
        const float before = v;
        v = WorldScale::Ease(200.0f, t * ms);
        CHECK(v >= before && v / before <= std::pow(4.0f, 0.0111f));
    }
    CHECK(std::abs(v - 200.0f) < 1.0f && WorldScale::Now() == v);
    CHECK(WorldScale::Target() == 200.0f);
    const float up = WorldScale::Ease(900.0f, 3011 * ms); // 20 ms after the last: clamped to 400, eased
    CHECK(up > v && up / v <= std::pow(4.0f, 0.0201f));
    WorldScale::Reset();
    CHECK(std::abs(WorldScale::Ease(50.0f, 4000 * ms) - 50.0f) < 1e-3f); // a new game: at once
    WorldScale::Reset();
}

// PSXR n-immersive: Camera Pullback and HUD Spacing on the three consoles: the core options (the game's
// own over the global one, clamped), only where the core lists them; the rows and their locks.
void PullbackAndSpacing() {
    g_name = "Camera Pullback and HUD Spacing";
    struct Console {
        const char *name, *prefix;
        std::string game;
        UI::Console id;
        FakeCore core;
    };
    FakeCore ps2 = FakeCore::Ps2Depth(), psp = FakeCore::Psp();
    ps2.options["armsx2_immersive"] = {"disabled", "enabled"};
    for (Console c : {Console{"PS1", "psxr_ps1", kCrash, UI::Console::PS1, FakeCore::Ps1()},
                      Console{"PS2", "armsx2", kDq8, UI::Console::PS2, ps2},
                      Console{"PSP", "psxr_psp", "ULUS-10251", UI::Console::PSP, psp}}) {
        const std::string pre = c.prefix;
        const std::string pull = pre + "_camera_pullback", x = pre + "_hud_spacing_x", y = pre + "_hud_spacing_y";
        MemorySettingsStore store;
        UI::SetDefaults(store);
        c.core.read_back[pre + "_immersive_ok"] = "true";
        StereoScreen s(store, c.game, c.name);
        // A core without them: nothing is sent, the rows aren't there.
        s.Attach(c.core.Access());
        CHECK(!c.core.values.count(pull) && !c.core.values.count(x) && !c.core.values.count(y));
        CHECK(!s.Caps().camera_pullback && !s.Caps().hud_spacing);
        s.Attach(StereoScreen::CoreAccess{});
        // One with them: the defaults change nothing, then any value in the range as it is.
        c.core.options[pull] = {"0", "-100", "300"};
        c.core.options[x] = c.core.options[y] = {"100", "0", "150"};
        s.Attach(c.core.Access());
        CHECK(s.Caps().camera_pullback && s.Caps().hud_spacing && s.Caps().immersive_eyes);
        CHECK(c.core.values[pull] == "0" && c.core.values[x] == "100" && c.core.values[y] == "100");
        // Immersive itself is off until the game is given it, on every console.
        CHECK(!ImmersiveModeOn(store, c.game) && !s.ImmersiveActive());
        CHECK(c.id == UI::Console::PSP ? c.core.values["psxr_psp_vr"] != "immersive"
                                       : c.core.values[pre + "_immersive"] != "enabled");
        UI::WriteSetting(store, UI::SettingId::CameraPullback, -55, UI::Scope::PerGame, c.game);
        UI::WriteSetting(store, UI::SettingId::HudSpacingX, 73, UI::Scope::PerGame, c.game);
        UI::WriteSetting(store, UI::SettingId::HudSpacingY, 0, UI::Scope::Global, c.game);
        CHECK(c.core.values[pull] == "-55" && c.core.values[x] == "73" && c.core.values[y] == "0");
        UI::WriteSetting(store, UI::SettingId::CameraPullback, 300, UI::Scope::Global, c.game);
        UI::WriteSetting(store, UI::SettingId::HudSpacingX, 150, UI::Scope::Global, c.game);
        CHECK(c.core.values[pull] == "-55" && c.core.values[x] == "73"); // the game's own values win
        store.Set(UI::PerGameKey(Keys::kCameraPullback, c.game), 900.0);
        store.Set(UI::PerGameKey(Keys::kHudSpacingX, c.game), -20.0);
        CHECK(c.core.values[pull] == "300" && c.core.values[x] == "0");
        // A game whose Immersive has no scale and one picture for both eyes (a PS2 profile without it).
        c.core.read_back[pre + "_immersive_3d"] = "false";
        CHECK(!s.Caps().immersive_eyes && !s.Caps().world_scale);
        s.Attach(StereoScreen::CoreAccess{});

        UI::SettingState st;
        st.has_game = true;
        st.scope = UI::Scope::PerGame;
        st.console = c.id;
        st.three_d.known = st.three_d.immersive = true;
        for (const auto id : {UI::SettingId::CameraPullback, UI::SettingId::HudSpacingX, UI::SettingId::HudSpacingY}) {
            const UI::SettingRow& row = UI::GetSettingRow(id);
            const bool camera = id == UI::SettingId::CameraPullback;
            CHECK(row.section == UI::MenuSection::Immersive && row.scope == UI::Scope::PerGame);
            CHECK(row.minimum == (camera ? -100 : 0) && row.maximum == (camera ? 300 : 150));
            CHECK(row.step == (camera ? 5 : 1) && row.default_value == (camera ? 0 : 100));
            CHECK(UI::IsShown(row, st));
            UI::SettingState now = st;
            (camera ? now.three_d.camera_pullback : now.three_d.hud_spacing) = false;
            CHECK(!UI::IsShown(row, now)); // nothing behind it in this core
            now = st;
            CHECK(UI::GetLock(row, now) == UI::Lock::NoImmersive);
            now.three_d.immersive_ok = true;
            CHECK(UI::GetLock(row, now) == UI::Lock::ImmersiveOff);
            now.Set(UI::SettingId::ImmersiveMode, 1);
            CHECK(UI::GetLock(row, now) == UI::Lock::None);
            now.three_d.world_scale = now.three_d.immersive_eyes = false;
            const UI::Lock lock = UI::GetLock(row, now);
            CHECK(lock == (camera ? UI::Lock::NoWorldScale : UI::Lock::NoHudSpacing));
            CHECK(!UI::ExplainLock(lock).empty());
        }
    }
    const UI::SettingRow& pullback = UI::GetSettingRow(UI::SettingId::CameraPullback);
    CHECK(UI::FormatValue(pullback, 0) == "Off" && UI::FormatValue(pullback, 100) == "+1.00 m" &&
          UI::FormatValue(pullback, -50) == "-0.50 m");
}

/// Immersive's picture where it is a window of the game's own: its size's values, their ease, and the
/// rows of Horizontal and Vertical Scale with their locks.
void WindowSize() {
    g_name = "Immersive's picture size";
    MemorySettingsStore store;
    UI::SetDefaults(store);
    LensScale::Size s = LensScale::Setting(store, kDq8);
    CHECK(s.size == 1.0f && s.across == 0 && s.up == 0);
    float now[2];
    LensScale::Reset();
    CHECK(!LensScale::Now(now));
    constexpr int64_t ms = 1'000'000;
    LensScale::Ease(s, 1000 * ms);
    CHECK(LensScale::Now(now) && now[0] == 1.0f && now[1] == 1.0f); // as shipped: the game's own
    store.Set(UI::PerGameKey(Keys::kImmersiveSize, kDq8), 2.0);
    UI::WriteSetting(store, UI::SettingId::ImmersiveScaleX, 50, UI::Scope::PerGame, kDq8);
    UI::WriteSetting(store, UI::SettingId::ImmersiveScaleY, -30, UI::Scope::PerGame, kDq8);
    CHECK(LensScale::Setting(store, kCrash).size == 1.0f); // a game's own
    s = LensScale::Setting(store, kDq8);
    CHECK(s.size == 2.0f && s.across == 50 && s.up == -30);
    float last = 1.0f;
    for (int64_t t = 1011; t < 4000; t += 11) {
        LensScale::Ease(s, t * ms);
        CHECK(LensScale::Now(now) && now[0] >= last - 1e-4f && now[0] - last < 0.1f); // no jump
        last = now[0];
    }
    CHECK(std::abs(now[0] - 3.0f) < 0.02f && std::abs(now[1] - 1.4f) < 0.02f);
    store.Set(UI::PerGameKey(Keys::kImmersiveSize, kDq8), 40.0);
    CHECK(LensScale::Setting(store, kDq8).size == 2.5f);
    LensScale::Reset();

    // The core says whether it draws a window at all, and whether this game's can be sized.
    FakeCore core = FakeCore::Ps2Depth();
    core.read_back["armsx2_immersive_ok"] = "true";
    StereoScreen screen(store, kDq8, "PS2");
    screen.Attach(core.Access());
    CHECK(!screen.Caps().immersive_window);
    core.read_back["armsx2_immersive_window"] = "false";
    CHECK(screen.Caps().immersive_window && !screen.Caps().immersive_window_sizes);
    core.read_back["armsx2_immersive_window"] = "true";
    CHECK(screen.Caps().immersive_window_sizes);
    screen.Attach(StereoScreen::CoreAccess{});

    UI::SettingState st;
    st.has_game = true;
    st.scope = UI::Scope::PerGame;
    st.console = UI::Console::PS2;
    st.three_d.known = st.three_d.immersive = true;
    for (const auto id : {UI::SettingId::ImmersiveScaleX, UI::SettingId::ImmersiveScaleY}) {
        const UI::SettingRow& row = UI::GetSettingRow(id);
        CHECK(row.minimum == -100 && row.maximum == 100 && row.step == 5 && row.default_value == 0);
        UI::SettingState n = st;
        CHECK(UI::IsShown(row, n) && UI::GetLock(row, n) == UI::Lock::NoImmersive);
        n.three_d.immersive_ok = true;
        CHECK(UI::GetLock(row, n) == UI::Lock::ImmersiveOff);
        n.Set(UI::SettingId::ImmersiveMode, 1);
        CHECK(UI::GetLock(row, n) == UI::Lock::None);
        n.three_d.immersive_window_sizes = false;
        CHECK(UI::GetLock(row, n) == UI::Lock::NoWindowSize && !UI::ExplainLock(UI::Lock::NoWindowSize).empty());
        n.three_d.immersive_window = false;
        CHECK(!UI::IsShown(row, n)); // PS1, PSP: the headset's whole view
    }
}

// Immersive's window (immersive_window.h): where it stands, that the world keeps its place when it
// moves, 3D Depth, and Fill View.
void ImmersiveWindowPlace() {
    g_name = "Immersive's window";
    namespace W = ImmersiveWindow;
    namespace L = FrameXr::Immersive::Layout;
    namespace Fx = FrameXr::Input;
    MemorySettingsStore store;
    UI::SetDefaults(store);
    CHECK(W::PitchSetting(store, kDq8) == 0.0f);
    store.Set(UI::PerGameKey(Keys::kImmersivePitch, kDq8), -7.5);
    CHECK(W::PitchSetting(store, kDq8) == -7.5f && W::PitchSetting(store, kCrash) == 0.0f);
    store.Set(UI::PerGameKey(Keys::kImmersivePitch, kDq8), 90.0);
    CHECK(W::PitchSetting(store, kDq8) == L::kMaxPitchDeg);

    // The Immersive Offset is every game's.
    CHECK(W::OffsetText(W::OffsetSetting(store)) == "None" && !W::OffsetSet(W::OffsetSetting(store)));
    W::WriteOffset(store, {1.5f, -0.5f});
    CHECK(W::OffsetText(W::OffsetSetting(store)) == "Right 1.5\u00b0, Down 0.5\u00b0");
    CHECK(W::OffsetSet(W::OffsetSetting(store)));
    W::WriteOffset(store, {-40.0f, 0.0f});
    CHECK(W::OffsetText(W::OffsetSetting(store)) == "Left 10.0\u00b0");

    // 3D Depth: its own value, and Off where the game's 3D is Off until it has one.
    CHECK(W::DepthSetting(store, kDq8) == 100);
    UI::WriteSetting(store, UI::SettingId::ThreeDDepth, 0, UI::Scope::PerGame, kDq8);
    CHECK(W::DepthSetting(store, kDq8) == 0 && W::DepthSetting(store, kCrash) == 100);
    UI::WriteSetting(store, UI::SettingId::ImmersiveDepth, 65, UI::Scope::PerGame, kDq8);
    CHECK(W::DepthSetting(store, kDq8) == 65);

    // Two eyes that see farther down than up, the head turned.
    const Fx::Quatf head = Fx::Normalized(Fx::Quatf{0.1f, 0.35f, 0.05f, 0.92f});
    XrView eyes[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    CoreFrame::EyeView from[2];
    for (int e = 0; e < 2; e++) {
        const Fx::Vec3f p = Fx::Rotate(head, Fx::Vec3f{e ? 0.032f : -0.032f, 0.0f, 0.0f});
        eyes[e].pose = {{head.x, head.y, head.z, head.w}, {p.x + 0.2f, p.y + 1.6f, p.z - 0.1f}};
        eyes[e].fov = {-0.9f, 0.9f, 0.7f, -0.9f};
        const XrPosef& at = eyes[e].pose;
        from[e].position[0] = at.position.x, from[e].position[1] = at.position.y, from[e].position[2] = at.position.z;
        from[e].orientation[0] = head.x, from[e].orientation[1] = head.y;
        from[e].orientation[2] = head.z, from[e].orientation[3] = head.w;
    }
    float half = 0.0f;
    const L::ViewFov view = W::ViewOf(eyes, &half);
    CHECK(std::abs(half - 0.032f) < 1e-5f && std::abs(L::ViewMiddlePitch(view) + 0.1f) < 1e-4f);

    const auto near = [](float a, float b) { return std::abs(a - b) < 2e-5f; };
    W::EyesChange change;
    CoreFrame::EyeView out[2] = {from[0], from[1]};
    W::Apply(change, out); // nothing to do: the very same numbers (PoseLead goes by them)
    CHECK(std::memcmp(out, from, sizeof out) == 0);
    // Down 5.7 degrees (the middle of the view) and 8 up, 3 to the right.
    change.turn = W::Turn(view, 8.0f, {3.0f, 0.0f});
    change.depth = 0.5f;
    W::Apply(change, out);
    const Fx::Quatf turned{out[0].orientation[0], out[0].orientation[1], out[0].orientation[2], out[0].orientation[3]};
    CHECK(std::memcmp(out[0].orientation, out[1].orientation, sizeof out[0].orientation) == 0);
    const Fx::Vec3f look = Fx::Rotate(Fx::Conjugate(head), Fx::Rotate(turned, Fx::Vec3f{0.0f, 0.0f, -1.0f}));
    CHECK(near(std::atan2(look.x, -look.z), 3.0f * L::kDegToRad)); // right
    CHECK(near(std::asin(look.y), 8.0f * L::kDegToRad - 0.1f));    // up
    // No roll in the head's frame, the eyes level across the window, half as far apart, the same middle.
    const Fx::Vec3f right = Fx::Rotate(turned, Fx::Vec3f{1.0f, 0.0f, 0.0f});
    CHECK(near(Fx::Rotate(Fx::Conjugate(head), right).y, 0.0f));
    const float axis[3] = {right.x, right.y, right.z};
    for (int i = 0; i < 3; i++) {
        CHECK(near(out[1].position[i] - out[0].position[i], axis[i] * 0.032f));
        CHECK(near(out[1].position[i] + out[0].position[i], from[1].position[i] + from[0].position[i]));
    }
    change.depth = 0.0f; // Off: both eyes in one place
    out[0] = from[0], out[1] = from[1];
    W::Apply(change, out);
    CHECK(near(out[0].position[0], out[1].position[0]) && near(out[0].position[2], out[1].position[2]));

    // Displays that look the same way: the very same numbers.
    out[0] = from[0], out[1] = from[1];
    W::MakeParallel(out);
    CHECK(std::memcmp(out, from, sizeof out) == 0);
    // A hair apart (0.05 degrees), as a runtime's rounding or a jitter leaves them: the same.
    CoreFrame::EyeView hair[2] = {from[0], from[1]};
    const Fx::Quatf bit = Fx::Multiply(head, Fx::Quatf{std::sin(0.025f * L::kDegToRad), 0.0f, 0.0f, std::cos(0.025f * L::kDegToRad)});
    hair[1].orientation[0] = bit.x, hair[1].orientation[1] = bit.y;
    hair[1].orientation[2] = bit.z, hair[1].orientation[3] = bit.w;
    out[0] = hair[0], out[1] = hair[1];
    W::MakeParallel(out);
    CHECK(std::memcmp(out, hair, sizeof out) == 0);
    // Canted 5 degrees outwards: both eyes look where the head does, where they were, and what each display shows
    // is in its picture.
    XrView canted[2] = {eyes[0], eyes[1]};
    const float tan_of[4] = {1.2f, 1.0f, 0.9f, 1.1f}; // left, right, up, down of the left eye, mirrored in the right
    for (int e = 0; e < 2; e++) {
        const float half_turn = (e ? -2.5f : 2.5f) * L::kDegToRad;
        const Fx::Quatf q = Fx::Multiply(head, Fx::Quatf{0.0f, std::sin(half_turn), 0.0f, std::cos(half_turn)});
        canted[e].pose.orientation = {q.x, q.y, q.z, q.w};
        out[e] = from[e];
        out[e].orientation[0] = q.x, out[e].orientation[1] = q.y;
        out[e].orientation[2] = q.z, out[e].orientation[3] = q.w;
        out[e].fov_tan[0] = tan_of[e ? 1 : 0], out[e].fov_tan[1] = tan_of[e ? 0 : 1];
        out[e].fov_tan[2] = tan_of[2], out[e].fov_tan[3] = tan_of[3];
    }
    const XrQuaternionf middle = W::HeadTurn(canted);
    W::MakeParallel(out);
    for (int e = 0; e < 2; e++) {
        CHECK(near(out[e].orientation[0], head.x) && near(out[e].orientation[1], head.y));
        CHECK(near(out[e].orientation[2], head.z) && near(out[e].orientation[3], head.w));
        CHECK(near(out[e].orientation[1], middle.y) && near(out[e].orientation[3], middle.w));
        CHECK(std::memcmp(out[e].position, from[e].position, sizeof out[e].position) == 0);
        // The outer edge (50.2 degrees) is 5 further out, the inner one (45) 5 further in.
        CHECK(near(out[e].fov_tan[e ? 1 : 0], std::tan(std::atan(1.2f) + 5.0f * L::kDegToRad)));
        CHECK(near(out[e].fov_tan[e ? 0 : 1], std::tan(std::atan(1.0f) - 5.0f * L::kDegToRad)));
        // The outer corners look taller from the head's middle.
        CHECK(out[e].fov_tan[2] > 0.9f && out[e].fov_tan[2] < 1.05f && out[e].fov_tan[3] > 1.1f && out[e].fov_tan[3] < 1.28f);
    }

    // Fill View: three quarters of the view across, Vertical Scale kept.
    const float across = L::DefaultCover(view, L::ViewMiddlePitch(view), 0.0f).tan_x * L::kFillAcrossShare;
    const L::Filled f = W::Fill(0.5f, view, 0.0f, -20);
    CHECK(f.covers && f.scale_x == 50 && f.scale_y == -20);
    CHECK(std::abs(0.5f * f.size * L::ScaleFactor(f.scale_x) - across) < 1e-3f);
    const L::Filled wide = W::Fill(across * 0.9f, view, 0.0f, 0); // little room: a smaller step
    CHECK(wide.covers && wide.scale_x <= 10 && wide.size >= 1.0f);
    CHECK(!W::Fill(0.0f, view, 0.0f, 0).covers);

    // The Qt page's row, there where each eye has a picture.
    UI::SettingState st;
    st.has_game = true;
    st.scope = UI::Scope::PerGame;
    st.three_d.known = st.three_d.immersive = st.three_d.immersive_ok = true;
    const UI::SettingRow& row = UI::GetSettingRow(UI::SettingId::ImmersiveDepth);
    CHECK(UI::IsShown(row, st) && UI::GetLock(row, st) == UI::Lock::ImmersiveOff);
    st.Set(UI::SettingId::ImmersiveMode, 1);
    CHECK(UI::GetLock(row, st) == UI::Lock::None);
    st.three_d.immersive_eyes = false;
    CHECK(!UI::IsShown(row, st));
}

/// Texture Filter: each console's own choices, each a value its core takes, the game's own over
/// the global one.
void TextureFilter() {
    struct Case {
        const char* console;
        const char* game;
        UI::Console id;
        std::map<std::string, std::vector<std::string>> core; ///< the core's options and values
    };
    const std::vector<Case> cases{
        {"PS1", "SCUS-94900", UI::Console::PS1,
         {{"psxr_ps1_texture_filter", {"Nearest", "BilinearBinAlpha", "JINC2BinAlpha", "xBRBinAlpha"}}}},
        {"PS2", "SLUS-21207", UI::Console::PS2,
         {{"armsx2_texture_filtering",
           {"Bilinear (PS2)", "Nearest", "Bilinear (Forced)", "Bilinear (Forced excluding sprites)"}},
          {"armsx2_anisotropic_filtering", {"0", "2", "4", "8", "16"}}}},
        {"PSP", "NPUH10125", UI::Console::PSP,
         {{"ppsspp_texture_filtering", {"Auto", "Nearest", "Linear", "Auto max quality"}}}}};
    for (const Case& c : cases) {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        const UI::SettingRow& row = UI::GetSettingRow(UI::TextureFilterRow(c.id));
        CHECK(row.key == TextureFilterKey(c.console) && row.scope == UI::Scope::PerGame);
        CHECK(row.options.size() == 4);
        StereoScreen s(store, c.game, c.console);
        FakeCore core = std::string(c.console) == "PS1"   ? FakeCore::Ps1()
                        : std::string(c.console) == "PSP" ? FakeCore::Psp()
                                                          : FakeCore::Ps2Depth();
        for (const auto& [key, values] : c.core) {
            core.options[key] = values;
        }
        s.Attach(core.Access());
        const auto now = [&] {
            std::string all;
            for (const auto& [key, values] : c.core) {
                const std::string& v = core.values[key];
                CHECK(std::find(values.begin(), values.end(), v) != values.end()); // the core has it
                all += v + "|";
            }
            return all;
        };
        const std::string start = now();
        for (const auto& [key, values] : c.core) {
            CHECK(core.values[key] == values.front()); // the default is the core's own
        }
        std::vector<std::string> seen{start};
        for (int i = 1; i < 4; i++) {
            store.Set(row.key, static_cast<int64_t>(i));
            const std::string v = now();
            CHECK(std::find(seen.begin(), seen.end(), v) == seen.end()); // each one is different
            seen.push_back(v);
        }
        store.Set(UI::PerGameKey(row.key, c.game), static_cast<int64_t>(0));
        CHECK(now() == start);
        s.Attach(StereoScreen::CoreAccess{});
    }
}

/// Black Frame Insertion is locked while it can't do anything, and never when turning it on is
/// what brings 120 Hz (Refresh Rate: Auto).
void BlackFrameInsertionLock() {
    const UI::SettingRow& row = UI::GetSettingRow(UI::SettingId::MotionClarityNormal);
    UI::SettingState st;
    st.console = UI::Console::PS1;
    st.refresh_rates = 0b111; // 72, 90, 120
    const auto lock = [&] { return UI::GetLock(row, st); };
    CHECK(lock() == UI::Lock::None); // at 120 Hz, or no headset session
    st.Set(UI::SettingId::RefreshRate, 90);
    st.bfi_uneven_hz = 90;
    CHECK(lock() == UI::Lock::NotAt120Hz);
    st.Set(UI::SettingId::RefreshRate, 0); // Off: the headset's own 90 Hz
    CHECK(lock() == UI::Lock::NotAt120Hz);
    st.Set(UI::SettingId::RefreshRate, 1); // Auto
    CHECK(lock() == UI::Lock::None);
    st.Set(UI::SettingId::RefreshRate, 120); // asked for, not there yet
    CHECK(lock() == UI::Lock::None);
    st.refresh_rates = 0b011;
    CHECK(lock() == UI::Lock::No120Hz);
    st.refresh_rates = 0b111;
    st.bfi_uneven_hz = 0;
    st.Set(UI::SettingId::ImmersiveMode, 1); // never locked in Immersive (Azahar's Full modes)
    CHECK(lock() == UI::Lock::None);
    st.has_game = true; // Immersive Mode on, but this game has none: it stays on the screen
    st.three_d.known = true;
    CHECK(lock() == UI::Lock::None);
    st.three_d.immersive_ok = true;
    CHECK(lock() == UI::Lock::None);
    st.Set(UI::SettingId::ImmersiveMode, 0);
    st.lossless_dll = true;
    st.Set(UI::SettingId::FrameGen, 1);
    CHECK(lock() == UI::Lock::FrameGenOn);
    st.Set(UI::SettingId::FrameGen, 0);
    st.layers_ok = true;
    st.Set(UI::SettingId::LayerSeparation, 3);
    st.Set(UI::SettingId::StereoStyle, Keys::kStereoStyleDiorama);
    CHECK(lock() == UI::Lock::DioramaOn);
    st.Set(UI::SettingId::StereoStyle, Keys::kStereoStyleScreen);
    CHECK(lock() == UI::Lock::None);
    for (const UI::Lock l : {UI::Lock::DioramaOn, UI::Lock::FrameGenOn, UI::Lock::NotAt120Hz,
                             UI::Lock::No120Hz}) {
        CHECK(!UI::ExplainLock(l).empty());
    }
}

/// Eye-Tracked Convergence: the rows and their locks, what the frame passes get, and a live
/// convergence that reaches the core but neither the store nor the player's Convergence.
void EyeTracked() {
    g_name = "eye-tracked convergence";
    namespace EC = EyeConvergence;
    MemorySettingsStore store;
    UI::SetDefaults(store);
    const auto shown = [](const UI::SettingState& st, UI::SettingId id) {
        const auto rows = UI::GetRows(UI::MenuSection::Display, st);
        return std::any_of(rows.begin(), rows.end(), [&](const auto* r) { return r->id == id; });
    };
    using enum UI::SettingId;
    UI::SettingState st;
    st.console = UI::Console::PS2;
    st.has_game = true;
    st.values = UI::ReadSettings(store, "");
    CHECK(st.Get(EyeTrackedConvergence) == 0.0 && st.Get(EyeConvergenceSpeed) == 25.0);
    st.Set(EyeTrackedConvergence, 1);
    CHECK(!shown(st, EyeTrackedConvergence) && !shown(st, EyeConvergenceSpeed)); // no eye tracking
    st.gaze_available = true;
    CHECK(shown(st, EyeTrackedConvergence) && shown(st, EyeConvergenceSpeed));
    st.Set(EyeTrackedConvergence, 0);
    CHECK(shown(st, EyeTrackedConvergence) && !shown(st, EyeConvergenceSpeed));
    const auto lock = [&] { return UI::GetLock(UI::GetSettingRow(EyeTrackedConvergence), st); };
    st.Set(ThreeDDepth, 0);
    CHECK(lock() == UI::Lock::No3D);
    st.Set(ThreeDDepth, 50);
    st.Set(ThreeDConversion, Keys::kThreeDGeometry);
    CHECK(lock() == UI::Lock::None);
    st.three_d.known = true;
    st.three_d.geometry_eyes = false;
    CHECK(lock() == UI::Lock::Not3DMode);
    st.Set(ThreeDConversion, Keys::kThreeDZBuffer);
    CHECK(lock() == UI::Lock::None);

    const std::string key = "psxr_ps1_stereo_convergence";
    EC::SetRows({true, 25});
    CHECK(!EC::On()); // no eye tracking: the row's value does nothing
    EC::SetRows({});
    EC::SetOffered(true);
    {
        FakeCore core = FakeCore::Ps1();
        StereoScreen s(store, kCrash, "PS1");
        s.Attach(core.Access());
        UI::WriteSetting(store, ThreeDDepth, 50, UI::Scope::PerGame, kCrash);
        UI::WriteSetting(store, ThreeDConversion, Keys::kThreeDGeometry, UI::Scope::PerGame, kCrash);
        UI::WriteSetting(store, Convergence, 20, UI::Scope::PerGame, kCrash);
        CHECK(!EC::On() && s.Caps().geometry_eyes);
        UI::WriteSetting(store, EyeTrackedConvergence, 1, UI::Scope::PerGame, kCrash);
        UI::WriteSetting(store, EyeConvergenceSpeed, 60, UI::Scope::PerGame, kCrash);
        CHECK(EC::On() && EC::GetRows().speed == 60);
        CHECK(EC::GetGeometry().kind == EC::Geometry::Kind::Offset && EC::GetGeometry().rest == 20.0f);
        const size_t before = core.sets.size();
        s.Poll();
        CHECK(core.sets.size() == before); // nothing to send
        EC::SetLive(-37.4f);
        s.Poll();
        CHECK(core.values[key] == "-37");
        EC::SetLive(-37.2f); // within the dead band
        s.Poll();
        CHECK(core.sets.size() == before + 1);
        CHECK(store.GetInt(UI::PerGameKey(Keys::kConvergence, kCrash), 0) == 20);
        // The player's Convergence changes meanwhile: the eyes keep the option, it's the new rest.
        UI::WriteSetting(store, Convergence, 40, UI::Scope::PerGame, kCrash);
        CHECK(core.values[key] == "-37" && EC::GetGeometry().rest == 40.0f);
        EC::SetLive(std::nullopt);
        s.Poll();
        CHECK(core.values[key] == "40");
        const size_t after = core.sets.size();
        s.Poll();
        CHECK(core.sets.size() == after);
        UI::WriteSetting(store, ThreeDConversion, Keys::kThreeDZBuffer, UI::Scope::PerGame, kCrash);
        CHECK(EC::On() && EC::GetGeometry().kind == EC::Geometry::Kind::None);
        UI::WriteSetting(store, ThreeDDepth, 0, UI::Scope::PerGame, kCrash);
        CHECK(!EC::On()); // plain 2D: the gaze isn't asked for
    }
    CHECK(!EC::On());
    {
        // PS2: only with a way past its settings (PsxrVrHost.cpp), never through the option.
        UI::WriteSetting(store, ThreeDDepth, 50, UI::Scope::PerGame, kDq8);
        UI::WriteSetting(store, ThreeDConversion, Keys::kThreeDGeometry, UI::Scope::PerGame, kDq8);
        UI::WriteSetting(store, EyeTrackedConvergence, 1, UI::Scope::PerGame, kDq8);
        FakeCore core = FakeCore::Ps2Depth();
        StereoScreen s(store, kDq8, "PS2");
        s.Attach(core.Access());
        CHECK(!s.Caps().geometry_eyes && !EC::On());
        std::optional<float> live;
        auto access = core.Access();
        access.set_live = [&](std::optional<float> c) { live = c; };
        s.Attach(std::move(access));
        CHECK(s.Caps().geometry_eyes && EC::On());
        CHECK(EC::GetGeometry().kind == EC::Geometry::Kind::Depth);
        CHECK(std::abs(EC::GetGeometry().far_shift - 0.02f) < 1e-5f); // 3D Depth 50: 100 %
        const size_t before = core.sets.size();
        EC::SetLive(12.5f);
        s.Poll();
        CHECK(live && *live == 12.5f && core.sets.size() == before);
        EC::SetLive(std::nullopt);
        s.Poll();
        CHECK(!live && core.sets.size() == before);
    }
}

int main() {
    DefaultOn();
    EyeTracked();
    OldSwitchRead();
    ConsolesOptions();
    ToggleImmersive();
    CoreWithoutStereo();
    CapsAndRows();
    DepthTurnsConversionOn();
    GameIs3D();
    ZBufferSink();
    Separation();
    InternalResolution();
    ImmersiveStaysOff();
    WorldScaleRow();
    PullbackAndSpacing();
    WindowSize();
    ImmersiveWindowPlace();
    TextureFilter();
    BlackFrameInsertionLock();
    std::printf("%s\n", g_failed ? "FAILED" : "all passed");
    return g_failed ? 1 : 0;
}
