// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next: the rows PSXR shows in Azahar VR's shared menu (src/vr_shared), one entry each: the
// setting behind it, what reads it at run time and how it is proven (builds/next-rows-scratch/
// gates.py: `gates.py all ps1 ps2 psp` runs every row shown on each console by the beam and
// fails a shown row it has no run for). A row with nothing behind it is not in the table, so it
// doesn't show; a row the game or mode can't use shows locked with its reason (menu_host.cpp
// MenuLock). LeftOutRows() lists what isn't in yet and why.
// The shared menu asks through core_rows.h's host rules, which read Capabilities::host_rows and
// host_tabs (PSXR's own common/alt_core_types.h): menu_host.cpp sets them for each frame's model.

#pragma once

#include <vector>

#include "frame_xr/menu/core_rows.h"
#include "frame_xr/menu/tab_menu.h"
#include "vr/menu/menu_settings.h"

namespace PSXR::VR::SharedMenu {

namespace Menu = FrameXr::Menu;

/// What a click on the row does (Azahar's MenuPanel::Click for the row's RowKind).
enum class Kind {
    Action, ///< a Main tab tile or a button: the shell does it
    Switch, ///< on and off
    Choice, ///< a segmented row: the choice's index
    Slider, ///< pressed, dragged and let go: one write
    Menu,   ///< opens its menu; an item is the choice's index
};

struct RowEntry {
    Menu::Id id;
    UI::SettingId setting; ///< None: an action; Internal Resolution: the console's (SettingOf)
    Kind kind;
    const char* reader;    ///< what does it at run time
    const char* proof;     ///< how it is shown to work (the gate run, gates.py)
};

/// The setting a row writes for the running console (Internal Resolution has one per console).
/// `immersive`: Immersive runs with a picture for each eye: 3D Depth is Immersive's own (Azahar's Full modes).
UI::SettingId SettingOf(const RowEntry& row, UI::Console console, bool immersive = false);

/// Every row PSXR shows, in no order (the menu has Azahar's).
const std::vector<RowEntry>& Rows();
const RowEntry* FindRow(Menu::Id id);

/// Rows Azahar's menu has for a game like PSXR's that don't show yet, and why: every id of
/// tab_menu.h that is no table row, isn't drawn and handled elsewhere (OtherPlaces) and isn't
/// purely another console's (OtherConsoles). shared_menu_test fails on an id in none of them.
struct LeftOut {
    std::vector<Menu::Id> ids;
    const char* row;
    const char* why;
};
const std::vector<LeftOut>& LeftOutRows();

/// Ids PSXR has, drawn and handled outside the table: the tabs, pages, scope and slots
/// (menu_panel.cpp), Edit Controls (menu_edit.cpp), the Mods tab (menu_mods.cpp), the Games tab,
/// the headers menu_host.cpp shows over their rows.
struct OtherPlace {
    Menu::Id id;
    const char* where;
};
const std::vector<OtherPlace>& OtherPlaces();

/// Ids only a 3DS, DS, GBA or Game Boy game, Kid Icarus: Uprising, PokeDaisy or the Homebrew tab
/// has (no reason each: the console or game says it).
const std::vector<Menu::Id>& OtherConsoles();

/// The shared menu's host rules (core_rows.h SetHostRules): rows and tabs from the bits below.
void InstallHostRules();
/// The Console section's button (Id::HostConsoleButton) for the running game: a string literal
/// ("Analog"), or "" for none. BuildModel sets it; the drawing thread reads it.
void SetConsoleButton(const char* name);
/// PSXR next-files: PSXR's Window has a Qt side (HostState::can_window): Add Folder and Use My Own
/// Image show (Qt's dialogs there). Any thread.
void SetHasWindow(bool window);
/// "PS1", "PS2", "PSP" for the console the caps are for (PSXR next-files: Add Cheat's code form).
const char* ConsoleName(const Menu::CoreCaps& caps);
bool HasWindow();
/// Its name where it shows (PS2).
inline constexpr const char* kAnalogButton = "Analog";
void ShowRow(Menu::CoreCaps& caps, Menu::Id id, bool shown);
void ShowTab(Menu::CoreCaps& caps, Menu::Tab tab, bool shown);
bool RowShown(const Menu::CoreCaps& caps, Menu::Id id);
bool TabShownByHost(const Menu::CoreCaps& caps, Menu::Tab tab);

} // namespace PSXR::VR::SharedMenu
