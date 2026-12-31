// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: the VR menu by a gamepad. Azahar's menu has a focus on its Games tab only (grid_focus.h);
// everywhere else a beam clicks. Here a focus goes over what the menu drew last (MenuLayout's
// hits): the D-pad and the left stick move it to the nearest thing that way, A clicks it.

#pragma once

#include <vector>

#include "frame_xr/menu/grid_focus.h"
#include "frame_xr/menu/tab_menu.h"

namespace PSXR::VR::SharedMenu {

namespace Menu = FrameXr::Menu;

/// What a gamepad can go to now: what a beam could click, but not the scrollbar. An open drop-down
/// menu's items or a question's buttons alone while one shows.
std::vector<Menu::MenuLayout::Hit> PadTargets(const Menu::MenuLayout& layout, const Menu::MenuModel& model,
                                              const Menu::MenuView& view);
/// The place in `hits` of the next one from `from` that way, -1 none. Up and down keep to the tabs
/// or to the page; left from the page's side goes to the tab that is open (`tab`).
int PadStep(const std::vector<Menu::MenuLayout::Hit>& hits, const Menu::MenuLayout::Hit& from,
            Menu::Focus::Dir dir, int tab);
int PadFind(const std::vector<Menu::MenuLayout::Hit>& hits, Menu::Target t);
/// The nearest to a point (not a tab, if there is anything else), -1 none.
int PadNearest(const std::vector<Menu::MenuLayout::Hit>& hits, float x, float y);

} // namespace PSXR::VR::SharedMenu
