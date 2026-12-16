// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_rows.h"

#include <algorithm>

#include "vr/post/post_shaders.h"

namespace PSXR::VR::SharedMenu {

namespace {

using Menu::Id;
using UI::SettingId;

static_assert(static_cast<std::size_t>(Menu::kIdCount) <=
              std::tuple_size_v<decltype(Menu::CoreCaps{}.host_rows)> * 64);
static_assert(static_cast<int>(Menu::Tab::Count) <= 32);

// The run that proves a row by controller input: builds/next-rows-scratch/gates.py's rows run on
// each console (xrmock with valve/frame_controller actions, a PS1, PS2 and PSP game running):
// the beam on the row as the menu draws it, the write logged, then the reader's own log line.
// gates.py fails a row shown on a console that its run doesn't use.
constexpr const char* kGate = "gate rows-<console>: beam, write, the reader's log line";

const std::vector<RowEntry> kRows = {
    // Main tab: the tiles (Azahar's), each a shell action.
    {Id::QuickSave, SettingId::None, Kind::Action, "vr_shell.cpp QuickSave (Request SaveState, quick)",
     "gate rows-<console> (tile, toast Quick Saved); gate ffmenu (View + Right Bumper)"},
    {Id::QuickLoad, SettingId::None, Kind::Action, "vr_shell.cpp QuickLoad (Request LoadState, quick)",
     "gate rows-<console> (tile, toast Quick Loaded); gate ffmenu (View + Left Bumper)"},
    {Id::SaveState, SettingId::None, Kind::Action, "vr_shell.cpp Request(SaveState, slot)",
     "gate rows-<console> (tile, then Slot 2)"},
    {Id::LoadState, SettingId::None, Kind::Action, "vr_shell.cpp Request(LoadState, slot)",
     "gate rows-<console> (tile, then Slot 2)"},
    {Id::Screenshot, SettingId::None, Kind::Action, "vr_shell.cpp Screenshot (CoreCommand::Screenshot)", kGate},
    {Id::Restart, SettingId::None, Kind::Action, "vr_shell.cpp Request(Reset)", kGate},
    {Id::CloseGame, SettingId::None, Kind::Action, "vr_shell.cpp Stop (CoreCommand::Unload)",
     "gate rows-<console> (tile, then Play on the Games tab)"},
    {Id::SwitchToFlat, SettingId::None, Kind::Action, "PsxrVrHost switch_to_flat (desktop only)", kGate},
    // Position: Azahar's Reset Position button, its size and curve rows.
    {Id::ResetPosition, SettingId::None, Kind::Action,
     "vr_shell.cpp recentre -> session.cpp Recentre (screen back in front of the head)", kGate},
    {Id::PrimaryScreenSize, SettingId::Size, Kind::Slider,
     "session.cpp place_screen (VR/screen_height, % of 1.0 m)", kGate},
    {Id::ScreenCurve, SettingId::ScreenCurve, Kind::Slider,
     "session.cpp cylinder layer (VR/screen_curve, degrees)", kGate},
    // Controls: Show Controllers (the drawing is the window lane's).
    {Id::ShowControllers, SettingId::ShowControllers, Kind::Switch,
     "VR/show_controllers (the window lane draws the controllers)", kGate},
    {Id::ControllersInFront, SettingId::ControllersInFront, Kind::Choice,
     "VR/controllers_in_front (the window lane draws the controllers)", kGate},
    // Stats tab: the rows are the stats themselves (menu_host.cpp FillStats).
    {Id::ShowStats, SettingId::ShowStats, Kind::Switch,
     "VR/show_stats (the window lane draws the panel)", kGate},
    {Id::StatsPosition, SettingId::StatsPosition, Kind::Choice,
     "VR/stats_position (the window lane draws the panel)", kGate},
    {Id::WristSide, SettingId::WristSide, Kind::Choice,
     "VR/wrist_side (the window lane's wrist displays)", kGate},
    // Settings, General
    {Id::MenuPausesGame, SettingId::MenuPausesGame, Kind::Switch,
     "vr_shell.cpp ApplyPause (VR/menu_pauses_game)", kGate},
    {Id::FastForwardSpeed, SettingId::FastForwardSpeed, Kind::Choice,
     "CoreControl::SetFastForwardSpeed (libretro pacing; PCSX2 TurboScalar)", kGate},
    {Id::FastForwardAudio, SettingId::FastForwardAudio, Kind::Menu,
     "PsxrCoreHost CoreAudio, PCSX2 SPU2 stretch (desktop); vr/audio Mixer (Android)", kGate},
    // Settings, Graphics: the 3D rows the running core has
    {Id::Depth3d, SettingId::ThreeDDepth, Kind::Slider, "stereo_screen.cpp (VR/3d_depth)", kGate},
    {Id::Synthetic3d, SettingId::ThreeDConversion, Kind::Choice,
     "stereo_screen.cpp (VR/3d_conversion)", kGate},
    {Id::HudDepth, SettingId::HudDepth, Kind::Slider, "stereo_screen.cpp (VR/hud_depth)", kGate},
    {Id::Convergence, SettingId::Convergence, Kind::Slider, "stereo_screen.cpp (VR/convergence)", kGate},
    {Id::HoloWindow, SettingId::WindowParallax, Kind::Switch,
     "stereo_screen.cpp ZBufferFor parallax (VR/window_parallax)", kGate},
    {Id::CameraZoom, SettingId::ThreeDFov, Kind::Slider, "stereo_screen.cpp <prefix>_3d_fov (VR/3d_fov)", kGate},
    {Id::DominantEye, SettingId::DominantEye, Kind::Choice,
     "stereo_screen.cpp <prefix>_dominant_eye, ZBufferFor (VR/dominant_eye)", kGate},
    // Settings, Graphics: the picture
    {Id::InternalResolution, SettingId::InternalResolutionPs2, Kind::Menu,
     "stereo_screen.cpp ScaleFor (VR/internal_resolution_ps1, _ps2, _psp)", kGate},
    {Id::DynamicResolution, SettingId::DynamicResolution, Kind::Switch,
     "dynamic_resolution.cpp Controller (VR/dynamic_resolution) -> stereo_screen.cpp drop", kGate},
    {Id::RefreshRate, SettingId::RefreshRate, Kind::Choice,
     "session.cpp FollowRefreshRate (VR/refresh_rate)", kGate},
    {Id::SuperResolution, SettingId::SuperResolution, Kind::Choice,
     "post/super_res (VR/super_resolution)", kGate},
    {Id::SuperResolutionSharpness, SettingId::SuperResolutionSharpness, Kind::Slider,
     "post/super_res (VR/super_resolution_sharpness)", kGate},
    {Id::FrameGen, SettingId::FrameGen, Kind::Choice, "framegen/frame_gen (VR/frame_gen)", kGate},
    {Id::FrameGenFlow, SettingId::FrameGenFlow, Kind::Slider, "framegen/frame_gen (VR/frame_gen_flow)", kGate},
    {Id::FoveatedRendering, SettingId::FoveatedRendering, Kind::Choice,
     "foveation (VR/foveated_rendering; PS2 only)", kGate},
    {Id::FoveationInnerRadius, SettingId::FoveationInnerRing, Kind::Slider, "foveation", kGate},
    {Id::FoveationMiddleRadius, SettingId::FoveationMiddleRing, Kind::Slider, "foveation", kGate},
    {Id::FoveationMiddleRate, SettingId::FoveationMiddleRate, Kind::Choice, "foveation", kGate},
    {Id::FoveationOuterRate, SettingId::FoveationOuterRate, Kind::Choice, "foveation", kGate},
    {Id::Shader, SettingId::Shader, Kind::Menu, "post/post_process (VR/shader)", kGate},
    {Id::ShaderStrength, SettingId::ShaderStrength, Kind::Slider, "post/post_process (VR/shader_strength)", kGate},
    {Id::CrtCurvature, SettingId::CrtCurvature, Kind::Slider, "post/post_process (VR/crt_curvature)", kGate},
    // Settings, Graphics: a 2D game's layers (the Diorama)
    {Id::LayerDepth, SettingId::LayerSeparation, Kind::Slider, "diorama (VR/layer_separation)", kGate},
    {Id::StereoStyle, SettingId::StereoStyle, Kind::Choice, "diorama (VR/stereo_style)", kGate},
    {Id::DioramaVolume, SettingId::LayerThickness, Kind::Choice, "diorama (VR/layer_thickness)", kGate},
    {Id::DioramaShadows, SettingId::DioramaShadows, Kind::Choice, "diorama (VR/diorama_shadows)", kGate},
    {Id::DioramaAutoDepth, SettingId::AutoDepth, Kind::Choice, "diorama (VR/auto_depth)", kGate},
    {Id::InvertDepth, SettingId::InvertDepth, Kind::Switch, "diorama (VR/invert_depth)", kGate},
    {Id::DepthEdges, SettingId::EdgeFill, Kind::Choice, "diorama (VR/edge_fill)", kGate},
    // Settings, Immersive
    {Id::ImmersiveMode, SettingId::ImmersiveMode, Kind::Menu,
     "stereo_screen.cpp ImmersiveActive (VR/immersive_mode)", kGate},
};

const std::vector<LeftOut> kLeftOut = {
    {"Main: PSXR's Window (Azahar's Window tile)",
     "PSXR's Qt window in the headset (src/vr/qt_mirror) isn't built yet"},
    {"Controls tab (Face Buttons, Show Controllers, Controllers in Front, Edit Controls, pages)",
     "Face Buttons is the Quest's only in PSXR; Show Controllers and Controllers in Front have "
     "no PSXR row or reader; Azahar's Edit Controls is the 3DS's remap: PSXR's chips "
     "(controls_page) need their page in the shared menu"},
    {"Position tab", "Distance and Size have no Azahar row; Screen Curve needs Azahar's steps checked"},
    {"Stats tab", "Show Stats, Stats Position and Wrist Side have no PSXR row or reader"},
    {"Settings, General: Background, Key Colour", "Chroma Key has no reader; Passthrough is Android only"},
    {"Settings, General: Fast Forward Speed, Fast Forward Audio, Window Scale",
     "no PSXR row (menu-fix declared their ids only); vr/audio reads Fast Forward Audio's key, "
     "nothing reads the other two"},
    {"Settings, General: Autosave, Menu Sounds", "not in PSXR yet (PLAN-2: they come along later)"},
    {"Settings, General: Report a Problem, About", "Report a Problem is hidden (PLAN-2); no About page in VR"},
    {"Settings, Graphics: Internal Resolution",
     "no PSXR row (ids only; the stereo screen reads the keys); PS1 goes to 16x and PSP to 10x, "
     "Azahar's choices stop at 8x"},
    {"Settings, Graphics: Refresh Rate",
     "no PSXR row (id only); the session reads Hz, Azahar's row is a choice of the runtime's rates"},
    {"Settings, Graphics: Dynamic Resolution", "no PSXR row or reader"},
    {"Settings, Graphics: Shader, Custom Shader, Shader Strength, CRT Curvature",
     "PSXR's shader list isn't Azahar's ShadersFor(core) list"},
    {"Settings, Graphics: Super Resolution, Sharpness, Frame Gen, Flow, Import Lossless.dll",
     "values to check against Azahar's choices, and Frame Gen's states"},
    {"Settings, Graphics: Foveated Rendering and its four rows", "values to check against Azahar's"},
    {"Settings, Graphics: Layer Separation, 3D Style, Shadows, Auto Depth, Invert Depth, Edge Fill",
     "Azahar's Layer Depth rows are the DS's: their values to map"},
    {"Settings, Graphics: Dominant Eye, 3D Field of View, Window Parallax",
     "Dominant Eye is in Azahar's Layer Depth block only; the other two have no Azahar row"},
    {"Settings, Immersive: Immersive Mode",
     "Azahar's choices name Ocarina of Time and Kid Icarus; PSXR's is On or Off"},
    {"Games tab: Search, Add Folder, a tile's Options (covers, Favourite)",
     "no keyboard on the shared menu yet, no folder picker in VR, no covers or favourites"},
};

bool HostRow(Id id, const Menu::CoreCaps& caps) {
    return RowShown(caps, id);
}

const char* ConsoleName(const Menu::CoreCaps& caps) {
    switch (caps.kind) {
    case Common::AltCore::CoreKind::PS1:
        return "PS1";
    case Common::AltCore::CoreKind::PSP:
        return "PSP";
    default:
        return "PS2";
    }
}

// A PSXR lock (UI::Lock) the menu shows with PSXR's own reason (menu_host.cpp MenuLock).
std::string HostLockText(uint8_t lock) {
    return UI::ExplainLock(static_cast<UI::Lock>(lock - Menu::kHostLock));
}

// Where Azahar's tooltip names what PSXR hasn't (a Primary Screen, Wide and Full immersive
// modes), PSXR's own (its settings table's).
std::string HostExplain(Id id, const Menu::CoreCaps&) {
    switch (id) {
    case Id::ImmersiveMode:
        return UI::GetSettingRow(SettingId::ImmersiveMode).tooltip;
    case Id::ScreenCurve:
        return UI::GetSettingRow(SettingId::ScreenCurve).tooltip;
    case Id::PrimaryScreenSize:
        return UI::GetSettingRow(SettingId::Size).tooltip;
    case Id::InternalResolution: // Azahar's for the 3DS (its GBA one says "Higher is sharper.")
        return UI::GetSettingRow(SettingId::InternalResolutionPs2).tooltip;
    default:
        return {};
    }
}

// A choice's tooltip where PSXR's settings table has its own (Super Resolution's SGSR 2 says
// PlayStation games where Azahar's says 3DS games).
std::string HostExplainOption(Id id, int index, const Menu::CoreCaps&) {
    const RowEntry* row = FindRow(id);
    if (!row || row->setting == SettingId::None || index < 0) {
        return {};
    }
    const auto& options = UI::GetSettingRow(row->setting).options;
    return index < static_cast<int>(options.size())
               ? options[static_cast<std::size_t>(index)].tooltip
               : std::string{};
}

// Immersive Mode is Off or On in PSXR (owner, PLAN-2): no other console's game names.
std::vector<std::string> HostImmersiveChoices(const Menu::CoreCaps&) {
    std::vector<std::string> out;
    for (const UI::SettingOption& o : UI::GetSettingRow(SettingId::ImmersiveMode).options) {
        out.push_back(o.label);
    }
    return out;
}

// The console's shaders (post_shaders.cpp ShadersFor), Azahar's values; Custom needs Azahar's
// file browser, which PSXR's menu hasn't, so it stays on the Qt page.
std::vector<int> HostShaders(const Menu::CoreCaps& caps) {
    std::vector<int> out;
    for (const Post::PostShaderId id : Post::ShadersFor(ConsoleName(caps))) {
        if (id != Post::PostShaderId::Custom) {
            out.push_back(static_cast<int>(id));
        }
    }
    return out;
}

bool HostTab(Menu::Tab tab, const Menu::CoreCaps& caps) {
    return TabShownByHost(caps, tab);
}

} // namespace

const std::vector<RowEntry>& Rows() {
    return kRows;
}

const RowEntry* FindRow(Menu::Id id) {
    const auto it = std::find_if(kRows.begin(), kRows.end(),
                                 [id](const RowEntry& r) { return r.id == id; });
    return it == kRows.end() ? nullptr : &*it;
}

UI::SettingId SettingOf(const RowEntry& row, UI::Console console) {
    if (row.id == Id::InternalResolution) {
        const SettingId own = UI::InternalResolutionRow(console);
        return own == SettingId::None ? SettingId::InternalResolutionPs2 : own;
    }
    return row.setting;
}

const std::vector<LeftOut>& LeftOutRows() {
    return kLeftOut;
}

void InstallHostRules() {
    Menu::HostRules rules;
    rules.row = &HostRow;
    rules.tab = &HostTab;
    rules.lock_text = &HostLockText;
    rules.explain = &HostExplain;
    rules.explain_option = &HostExplainOption;
    rules.immersive_choices = &HostImmersiveChoices;
    rules.shaders = &HostShaders;
    // Dynamic Resolution's floor is the Internal Resolution setting, its ceiling Immersive's two
    // steps over it: at 1x it still has steps (owner, PLAN-2).
    rules.own_dynamic_resolution_lock = true;
    Menu::SetHostRules(rules);
}

void ShowRow(Menu::CoreCaps& caps, Menu::Id id, bool shown) {
    const auto i = static_cast<std::size_t>(id);
    const uint64_t bit = uint64_t{1} << (i % 64);
    caps.host_rows[i / 64] = shown ? caps.host_rows[i / 64] | bit : caps.host_rows[i / 64] & ~bit;
}

void ShowTab(Menu::CoreCaps& caps, Menu::Tab tab, bool shown) {
    const uint32_t bit = 1u << static_cast<uint32_t>(tab);
    caps.host_tabs = shown ? caps.host_tabs | bit : caps.host_tabs & ~bit;
}

bool RowShown(const Menu::CoreCaps& caps, Menu::Id id) {
    const auto i = static_cast<std::size_t>(id);
    return i < caps.host_rows.size() * 64 && (caps.host_rows[i / 64] >> (i % 64)) & 1u;
}

bool TabShownByHost(const Menu::CoreCaps& caps, Menu::Tab tab) {
    return (caps.host_tabs >> static_cast<uint32_t>(tab)) & 1u;
}

} // namespace PSXR::VR::SharedMenu
