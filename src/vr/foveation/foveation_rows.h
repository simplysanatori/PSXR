// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR foveation: the Foveated Rendering row and its four ring rows (owner, 2026-12-09: one row,
// Azahar VR's names, choices, tooltips and order, tab_menu.cpp ~766-785; Settings, Graphics,
// before Shader). Picking a level sets the ring rows to its preset (Azahar's menu_panel.cpp).
// Greyed out with the owner's hint where the device can't foveate. PS2 only until the PS1 and
// PSP cores answer RETRO_ENVIRONMENT_PSXR_GET_FOVEATION.

#pragma once

#include <string>
#include <vector>

#include "vr/foveation/foveation_settings.h"
#include "vr/menu/menu_settings.h"

namespace PSXR::VR::Foveation {

/// The owner's hint (2026-12-09) for a device or runtime that can't foveate.
inline constexpr const char* kCannotFoveate = "This VR runtime or GPU cannot foveate.";

/// Appends the five rows (MakeRows, before the Shader block).
void AddRows(std::vector<UI::SettingRow>& rows);
/// Lock::CannotFoveate for the five rows where the device can't; else Lock::None.
UI::Lock RowLock(const UI::SettingRow& row, const UI::SettingState& state);
/// After a row is written: a level brings its preset's rings (same scope).
void AfterWrite(SettingsStore& store, UI::SettingId id, double value, UI::Scope scope,
                const std::string& game);
} // namespace PSXR::VR::Foveation
