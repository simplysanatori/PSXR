// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: the Mods tab inside PSXR's VR menu (vr/menu/vr_menu.h). Azahar's tab draws itself
// and keeps its own hits (TabMenu); PSXR's menu is a list of widgets that the pointer, the pad and
// the tooltip work. So the tab gives one widget that draws the whole tab (Kind::Mods, no item),
// then one widget for each of its hits (Kind::Mods, MenuItem::Mods, the hit's target in `index`),
// which draw nothing. A press on one comes back to Activate.

#pragma once

#include <vector>

#include "vr/menu/menu_controller.h"
#include "vr/menu/vr_menu.h"

namespace PSXR::VR::Mods {

/// The tab's widgets (after the rail's), for the menu's pane.
void AddWidgets(const UI::MenuState& state, std::vector<UI::MenuWidget>* out);
/// Draws the tab (the drawing thread; `kit` has begun the menu's canvas).
void Draw(FrameXr::Menu::Kit* kit, const UI::MenuState& state);
/// A press on one of the tab's widgets: the view changes here, the rest goes to the service.
std::vector<UI::MenuEvent> Activate(UI::MenuState* state, const UI::MenuWidget& widget);
/// B: a question or a page of the tab closes first (true); false leaves it to the menu.
bool Back(UI::MenuState* state);
/// Each XR frame while the menu is open: the newest model, the progress rings' step, and the
/// list scrolled so the D-Pad's row shows whole.
void Sync(UI::MenuState* state);
/// The menu's pane, right of the rail (vr_menu.cpp PANE).
FrameXr::Menu::Rect Pane();

} // namespace PSXR::VR::Mods
