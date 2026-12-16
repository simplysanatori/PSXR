// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_rows.h"

#include <algorithm>

namespace PSXR::VR::SharedMenu {

namespace {

using Menu::Id;
using UI::SettingId;

static_assert(static_cast<std::size_t>(Menu::kIdCount) <=
              std::tuple_size_v<decltype(Menu::CoreCaps{}.host_rows)> * 64);
static_assert(static_cast<int>(Menu::Tab::Count) <= 32);

// The run that proves a row by controller input (builds/next-scratch/gates.py, xrmock with
// valve/frame_controller actions and a PSP game running); shared_menu_test checks the same
// writes through TabMenu's own layout.
constexpr const char* kRowsRun = "gate rows (beam click)";
constexpr const char* kSliderRun = "gate rows (beam press, drag, let go: one write)";

const std::vector<RowEntry> kRows = {
    // Main tab: the tiles (Azahar's), each a shell action.
    {Id::QuickSave, SettingId::None, "vr_shell.cpp QuickSave (Request SaveState, quick)",
     "gate rows (tile, toast Quick Saved); gate ffmenu (View + Right Bumper)"},
    {Id::QuickLoad, SettingId::None, "vr_shell.cpp QuickLoad (Request LoadState, quick)",
     "gate rows (tile, toast Quick Loaded); gate ffmenu (View + Left Bumper)"},
    {Id::SaveState, SettingId::None, "vr_shell.cpp Request(SaveState, slot)",
     "gate rows (tile, then Slot 2)"},
    {Id::LoadState, SettingId::None, "vr_shell.cpp Request(LoadState, slot)",
     "gate rows (tile, then Slot 2)"},
    {Id::Screenshot, SettingId::None, "vr_shell.cpp Screenshot (CoreCommand::Screenshot)", kRowsRun},
    {Id::Restart, SettingId::None, "vr_shell.cpp Request(Reset)", kRowsRun},
    {Id::CloseGame, SettingId::None, "vr_shell.cpp Stop (CoreCommand::Unload)",
     "gate rows (tile, then Play on the Games tab)"},
    {Id::SwitchToFlat, SettingId::None, "PsxrVrHost switch_to_flat (desktop only)", kRowsRun},
    {Id::AzaharWindow, SettingId::None,
     "vr_shell.cpp Action::Window (pcsx2-qt/PSXR FrameMirror::SetMenuWindow, desktop only)",
     "gate window (tile, the window by beam, B back to the menu)"},
    // Settings, General
    {Id::MenuPausesGame, SettingId::MenuPausesGame, "vr_shell.cpp ApplyPause (VR/menu_pauses_game)",
     "gate rows (switch off resumes, on pauses)"},
    {Id::DownloadGameCovers, SettingId::DownloadGameCovers,
     "covers/cover_feed.cpp (VR/download_game_covers)", "mods-lane covers run (switch on: covers come)"},
    // Settings, Graphics: the 3D rows the running core has (PSXR's own locks hide the rest)
    {Id::Depth3d, SettingId::ThreeDDepth, "stereo_screen.cpp (VR/3d_depth)", kSliderRun},
    {Id::Synthetic3d, SettingId::ThreeDConversion, "stereo_screen.cpp (VR/3d_conversion)",
     "gate pointer3d-stick (Off, kept across a reopen, Geometry 3D); gate rows (Z-Buffer 3D)"},
    {Id::HudDepth, SettingId::HudDepth, "stereo_screen.cpp (VR/hud_depth)",
     "gate rows (in Z-Buffer 3D: PPSSPP has none in Geometry 3D)"},
    {Id::Convergence, SettingId::Convergence, "stereo_screen.cpp (VR/convergence)", kSliderRun},
};

const std::vector<LeftOut> kLeftOut = {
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
    {"Games tab: Search, Add Folder, a tile's Options (Choose Another Cover, Favourite), "
     "Settings' Download Thumbnails",
     "no keyboard on the shared menu yet, no folder picker in VR; covers come with Download Game "
     "Covers only (no Download Thumbnails? dialog, no tile Options or favourites yet)"},
};

bool HostRow(Id id, const Menu::CoreCaps& caps) {
    return RowShown(caps, id);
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

const std::vector<LeftOut>& LeftOutRows() {
    return kLeftOut;
}

void InstallHostRules() {
    Menu::HostRules rules;
    rules.row = &HostRow;
    rules.tab = &HostTab;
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
