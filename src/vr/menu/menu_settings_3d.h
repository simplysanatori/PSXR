// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR host3d: the 3D rows of the settings table (Settings, Display): 3D Conversion and the rows
// that tune it, with Azahar VR's names, ranges and tooltips (notes/3D-NAMES.md, approved table),
// and which of them the running game's core can use (ThreeDCaps). Kept apart from
// menu_settings.cpp so the table's own rows stay as they are.

#pragma once

#include <string>
#include <vector>

#include "vr/menu/menu_settings.h"

namespace PSXR::VR::UI {

/// Appends the 3D rows, in menu order (MakeRows, after Display).
void AddThreeDRows(std::vector<SettingRow>& rows);
/// Why a 3D row can't be changed now: Off (No3D), or a row the chosen mode can't use
/// (Not3DMode); Lock::None for every other row.
Lock ThreeDLock(const SettingRow& row, const SettingState& state);
std::string ExplainThreeDLock(Lock lock);
/// 3D Conversion's choices: only the modes the core has (Off always).
void ThreeDOptions(const SettingRow& row, const SettingState& state,
                   std::vector<SettingOption>* options);
/// The row as the menu shows it: 3D Conversion with one mode only (the core has Geometry 3D but no
/// depth, or the other way round) is "Stereoscopic 3D", Off / On, storing that mode's value
/// (owner, 2026-12-09: name the technique only when there is a choice). Any other row as it is.
const SettingRow* ThreeDRowFor(const SettingRow* row, const SettingState& state);
/// True for the rows that tune 3D Conversion (not 3D Conversion itself).
bool IsThreeDTuning(SettingId id);

} // namespace PSXR::VR::UI
