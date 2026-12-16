// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_rows.h"

#include <algorithm>
#include <atomic>
#include <string>

#include "vr/post/post_shaders.h"

namespace PSXR::VR::SharedMenu {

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
// A row whose drawing is the window lane's: the gate proves the beam and the write only.
constexpr const char* kWindowLane = "gate rows-<console>: beam and write only (the window lane draws it)";

// The Console section's button for the running game (a literal: the drawing thread reads it).
std::atomic<const char*> g_console_button{""};
std::atomic<bool> g_has_window{false}; ///< PSXR next-files (SetHasWindow)

const std::vector<RowEntry> kRows = {
    // Main tab: the tiles (Azahar's), each a shell action.
    {Id::QuickSave, SettingId::None, Kind::Action, "vr_shell.cpp QuickSave (Request SaveState, quick)",
     "gate main-<console> (tile)"},
    {Id::QuickLoad, SettingId::None, Kind::Action, "vr_shell.cpp QuickLoad (Request LoadState, quick)",
     "gate main-<console> (tile)"},
    {Id::SaveState, SettingId::None, Kind::Action, "vr_shell.cpp Request(SaveState, slot)",
     "gate main-<console> (tile, then Slot 2)"},
    {Id::LoadState, SettingId::None, Kind::Action, "vr_shell.cpp Request(LoadState, slot)",
     "gate main-<console> (tile, then Slot 2)"},
    {Id::Screenshot, SettingId::None, Kind::Action, "vr_shell.cpp Screenshot (CoreCommand::Screenshot)",
     "gate main-<console> (tile)"},
    {Id::Restart, SettingId::None, Kind::Action, "vr_shell.cpp Request(Reset)", "gate main-<console> (tile)"},
    {Id::CloseGame, SettingId::None, Kind::Action, "vr_shell.cpp Stop (CoreCommand::Unload)",
     "gate main-<console> (tile, then Play on the Games tab)"},
    {Id::SwitchToFlat, SettingId::None, Kind::Action, "PsxrVrHost switch_to_flat (desktop only)",
     "gate main-<console> (tile)"},
    {Id::AzaharWindow, SettingId::None, Kind::Action,
     "vr_shell.cpp Action::Window (pcsx2-qt/PSXR FrameMirror::SetMenuWindow, desktop only)",
     "the window lane's gate window (tile, the window by beam, B back to the menu)"},
    // Position: Azahar's Reset Position button, its size and curve rows.
    {Id::ResetPosition, SettingId::None, Kind::Action,
     "vr_shell.cpp recentre -> session.cpp Recentre (screen back in front of the head)", kGate},
    {Id::PrimaryScreenSize, SettingId::Size, Kind::Slider,
     "session.cpp place_screen (VR/screen_height, % of 1.0 m)", kGate},
    {Id::ScreenCurve, SettingId::ScreenCurve, Kind::Slider,
     "session.cpp cylinder layer (VR/screen_curve, degrees)", kGate},
    // Controls: Show Controllers (the drawing is the window lane's).
    {Id::ShowControllers, SettingId::ShowControllers, Kind::Switch,
     "VR/show_controllers (the window lane draws the controllers)", kWindowLane},
    {Id::ControllersInFront, SettingId::ControllersInFront, Kind::Choice,
     "VR/controllers_in_front (the window lane draws the controllers)", kWindowLane},
    // Settings, Console: the console's own button (PLAN-2: PSXR's Window took its Main tile).
    // PS1 and PS2; the PSP has no Home here.
    {Id::HostConsoleButton, SettingId::None, Kind::Action,
     "vr_shell.cpp Analog (CoreCommand::Analog -> PsxrVrHost Pad::SetControllerState PAD_ANALOG; PS1: "
     "input id PSXR_DEVICE_ID_JOYPAD_ANALOG)",
     "gate rows-ps2: beam, PCSX2's OSD 'Analog light is now on/off'"},
    // Stats tab: the 17 stats under these rows are stats_source.cpp's (vr_shell.cpp FillStats).
    {Id::ShowStats, SettingId::ShowStats, Kind::Switch,
     "VR/show_stats (the window lane draws the panel)", kWindowLane},
    {Id::StatsPosition, SettingId::StatsPosition, Kind::Choice,
     "VR/stats_position (the window lane draws the panel)", kWindowLane},
    {Id::WristSide, SettingId::WristSide, Kind::Choice,
     "VR/wrist_side (the window lane's wrist displays)", kWindowLane},
    // Settings, General
    {Id::MenuPausesGame, SettingId::MenuPausesGame, Kind::Switch,
     "vr_shell.cpp ApplyPause (VR/menu_pauses_game)", kGate},
    {Id::DownloadGameCovers, SettingId::DownloadGameCovers, Kind::Switch,
     "covers/cover_feed.cpp (VR/download_game_covers)",
     "the mods lane's covers run (switch on: covers come)"},
    {Id::FastForwardSpeed, SettingId::FastForwardSpeed, Kind::Choice,
     "CoreControl::SetFastForwardSpeed (libretro pacing; PCSX2 TurboScalar)",
     "gate rows-<console>: the write, then View + Right Trigger: the game's frames over the time"},
    {Id::FastForwardAudio, SettingId::FastForwardAudio, Kind::Menu,
     "PsxrCoreHost CoreAudio, PCSX2 SPU2 stretch (desktop); vr/audio Mixer (Android)",
     "gate rows-<console>: the write, then View + Right Trigger: the sound's line"},
    // PSXR next-controls: Azahar's Saves rows (vr_shell.cpp's autosaves, vr/shell/autosave.h)
    {Id::Autosave, SettingId::Autosave, Kind::Switch,
     "vr_shell.cpp AutosaveTick, menu open, quit (VR/autosave)",
     "cgates.py autosave-<console>: the switch, then the timer's autosave in the log and its file"},
    // Azahar draws it as a slider of five stops (the panel writes the stop when it is let go);
    // PSXR's value is one of the five minutes, a choice (the Qt page's buttons).
    {Id::AutosaveEvery, SettingId::AutosaveEvery, Kind::Choice,
     "vr_shell.cpp AutosaveTick (VR/autosave_every, minutes)",
     "cgates.py autosave-<console>: the write, then the timer's autosave after that many minutes"},
    {Id::AutosaveKeep, SettingId::AutosaveKeep, Kind::Slider,
     "autosave.cpp Prune after each autosave (VR/autosave_keep)",
     "cgates.py autosave-<console>: the write, then the card's list as long as Keep"},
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
     "dynamic_res.cpp, Azahar's controller: the drop to stereo_screen.cpp ScaleFor (VR/dynamic_resolution)",
     "gate rows-<console> (the write), dynres-<console>: down a step under load, back up after"},
    {Id::RefreshRate, SettingId::RefreshRate, Kind::Choice,
     "session.cpp FollowRefreshRate (VR/refresh_rate)", kGate},
    {Id::SuperResolution, SettingId::SuperResolution, Kind::Choice,
     "post/super_res (VR/super_resolution)", kGate},
    {Id::SuperResolutionSharpness, SettingId::SuperResolutionSharpness, Kind::Slider,
     "post/super_res (VR/super_resolution_sharpness)", kGate},
    {Id::FrameGen, SettingId::FrameGen, Kind::Choice, "framegen/frame_gen (VR/frame_gen)", kGate},
    {Id::FrameGenFlow, SettingId::FrameGenFlow, Kind::Slider, "framegen/frame_gen (VR/frame_gen_flow)", kGate},
    {Id::FoveatedRendering, SettingId::FoveatedRendering, Kind::Choice,
     "pcsx2 GSFoveationVK (VR/foveated_rendering; PS2 only, its line in emulog.txt)", kGate},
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
    {"Controls tab: the pages (In Game / Azahar's Window)",
     "PSXR has one table for the game; the window has no pad of its own. Edit Controls is in "
     "(menu_edit.cpp, vr_shared 0011), the picture too (controls_page GetPadPicture)"},
    {"Controls tab: Face Buttons", "the Frame's choices are Nintendo's and Xbox's labels (the "
     "Frame's four are the PlayStation diamond already); Quest's PcFaceButtons has By Label, which "
     "writes nothing in PSXR (its row is By Position and Alternate), and xrmock runs the Frame's "
     "controllers only"},
    {"Settings, Console: Home on PSP", "the PSP core has no Home input"},
    {"Position tab: Distance, Window Scale",
     "Distance has no Azahar row; Window Scale is the window lane's (not landed)"},
    {"Stats tab: GPU (Azahar's own GPU time)",
     "GPU is the sysfs reading (Adreno's on the Frame and Quest), '-' where there is none: the "
     "game's GPU time (vr/dynamic_res_timer) is timed only while Dynamic Resolution is on; the "
     "other 16 stats are in (stats_source.h, gates.py Stats tab)"},
    {"Settings, General: Background, Key Colour", "no reader in PSXR (Passthrough is Android only)"},
    {"Settings, General: Menu Sounds", "where its sounds come from is the owner's call"},
    {"Settings, General: Report a Problem, About", "Report a Problem is hidden (PLAN-2); no About page in VR"},
    {"Settings, Graphics: Edge Fill's Overscan", "no PSXR value: the choice writes nothing"},
};

bool HostRow(Id id, const Menu::CoreCaps& caps) {
    if (id == Id::GameOptions) { // PSXR covers: a tile's three dots (menu_panel.cpp GamesAction)
        return true;
    }
    if (id == Id::GamesSearch) { // PSXR next-files: the game keyboard over the menu
        return true;
    }
    // PSXR next-files: Custom Shader's file and Import Lossless.dll: the mods service's browser
    // (the shared rows show them under Shader on Custom and Frame Generation on)
    if (id == Id::BrowseShader || id == Id::ImportLosslessDll) {
        return true;
    }
    // PSXR next-files: Add Cheat (the game keyboard), Install Cheat File and Install from Zip (the
    // mods service's browser) for every console's cheats and packs (vr_shared 0020)
    if (id == Id::AddCheat || id == Id::InstallCheatFile || id == Id::InstallFromZip) {
        return true;
    }
    // PSXR next-files: Add Folder and a tile's Use My Own Image open Qt's dialog in PSXR's Window,
    // as Azahar's in its window; without one (Android) they're left out (vr_shared 0010)
    if (id == Id::GamesAddFolder || id == Id::GameOption) {
        return g_has_window.load();
    }
    return RowShown(caps, id);
}


// A PSXR lock (UI::Lock) the menu shows with PSXR's own reason (menu_host.cpp MenuLock).
std::string HostLockText(uint8_t lock) {
    return UI::ExplainLock(static_cast<UI::Lock>(lock - Menu::kHostLock));
}

// Where Azahar's tooltip names what PSXR hasn't (a Primary Screen, Wide and Full immersive
// modes), PSXR's own (its settings table's).
std::string HostExplain(Id id, const Menu::CoreCaps&) {
    switch (id) {
    case Id::HostConsoleButton: // draft
        return "Presses the controller's Analog button.";
    case Id::ImmersiveMode:
        return UI::GetSettingRow(SettingId::ImmersiveMode).tooltip;
    case Id::ScreenCurve:
        return UI::GetSettingRow(SettingId::ScreenCurve).tooltip;
    case Id::PrimaryScreenSize:
        return UI::GetSettingRow(SettingId::Size).tooltip;
    case Id::InternalResolution: // Azahar's for the 3DS (its GBA one says "Higher is sharper.")
        return UI::GetSettingRow(SettingId::InternalResolutionPs2).tooltip;
    case Id::FastForwardSpeed: // Azahar's picks "Menu + Right Trigger" off its own controls; PSXR's
        return UI::GetSettingRow(SettingId::FastForwardSpeed).tooltip; // chord is View + Right Trigger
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
    // PSXR next-files: Custom too (its file from Install from Zip's browser, BrowseShader)
    for (const Post::PostShaderId id : Post::ShadersFor(ConsoleName(caps))) {
        out.push_back(static_cast<int>(id));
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

void SetConsoleButton(const char* name) {
    g_console_button.store(name ? name : "");
}

void SetHasWindow(bool window) {
    g_has_window.store(window);
}

bool HasWindow() {
    return g_has_window.load();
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
    rules.console_button = [] { return std::string{g_console_button.load()}; };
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
