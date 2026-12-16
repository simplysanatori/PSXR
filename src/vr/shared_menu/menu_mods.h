// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next: the Mods tab's part of Azahar VR's MenuPanel (src/frame_xr/menu_panel.cpp,
// c00087c07) on PSXR's side, function by function: the model the mods service published
// (BuildModel's Mods part and its progress rings, lines 1244-1700), what a click on the tab does
// (Click, 3295-3710), and B on its pages and dialogs (Frame, 4514-4560). What it asks for goes to
// the mods service through vr/mods/mods_bus.h, as Azahar's goes to its Qt side (frame_mods.cpp).
// Azahar's parts PSXR has no service for (CTGP-7, Angel's Aim, PokeDaisy, a pack's Customize page,
// Optimize for Frame) are left out with the rows. PSXR next-files: Add Cheat, Install from Zip's
// page (the service's file browser) and Preload (its question with the numbers) are in.

#pragma once

#include <cstdint>
#include <vector>

#include "frame_xr/menu/tab_menu.h"
#include "vr/shared_menu/menu_host.h"

namespace PSXR::VR::SharedMenu {

/// After BuildModel, each frame: the service's Mods tab (model.mods), the tab and its segments
/// shown (CoreCaps), the rings' step, and the requests Azahar repeats until answered
/// (LoadModCatalog, TexturesShown).
void FillMods(Menu::MenuModel& model, Menu::MenuView& view, int64_t now_ms);

/// MenuPanel::Click's Mods tab cases; true when `t` was one of them.
bool ModsClick(Menu::Target t, const Menu::MenuModel& model, Menu::MenuView& view,
               std::vector<Event>* events);

/// PSXR next-files: Azahar's ZipShown: Install from Zip's page shows now.
bool ZipShown(const Menu::MenuModel& model, const Menu::MenuView& view);
/// PSXR next-files: the file browser for Graphics' Custom Shader and Import Lossless.dll (Azahar's
/// InstallFromZip with per_game); `current`: the custom shader now (the browser starts by it).
void OpenFileBrowser(Menu::ZipTarget target, bool per_game, const std::string& current);

/// B on the Mods tab (a dialog's Cancel, then a page's back): what to click, {} for nothing.
Menu::Target ModsBack(const Menu::MenuModel& model, const Menu::MenuView& view);

} // namespace PSXR::VR::SharedMenu
