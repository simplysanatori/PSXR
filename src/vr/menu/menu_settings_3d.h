// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR host3d: the 3D rows of the settings table, in Azahar VR's places (owner, 2026-12-09, the
// same in Boto VR): the Graphics section (MenuSection::Display) starts with a "Stereoscopic 3D"
// header, 3D Depth first (0 is Off: plain 2D, both eyes the same picture), then 3D Conversion
// (only where the core has both Z-Buffer 3D and Geometry 3D: with one kind, 3D Depth is the
// switch), Window Parallax, HUD Depth, Convergence, 3D Field of View (Azahar's order,
// tab_menu.cpp) and Dominant Eye, all locked while 3D Depth is Off. The Immersive section starts
// with Immersive Mode: Off / On, locked for a game whose core says it has no Immersive. Names,
// ranges and tooltips: notes/3D-NAMES.md's approved table. Kept apart from menu_settings.cpp so
// the table's own rows stay as they are.

#pragma once

#include <string>
#include <vector>

#include "vr/menu/menu_settings.h"

namespace PSXR::VR::UI {

/// Appends the 3D rows and Immersive Mode, in menu order (MakeRows, at the start of Graphics).
void AddThreeDRows(std::vector<SettingRow>& rows);
/// Why a 3D row can't be changed now (3D Depth Off, a row the kind of 3D can't use, Immersive
/// the game hasn't); Lock::None for every other row.
Lock ThreeDLock(const SettingRow& row, const SettingState& state);
std::string ExplainThreeDLock(Lock lock);
/// 3D Conversion's choices: only the kinds the core has (Off always).
void ThreeDOptions(const SettingRow& row, const SettingState& state,
                   std::vector<SettingOption>* options);
/// 3D Conversion is on the menu only where there is a choice.
bool ThreeDShown(const SettingRow& row, const SettingState& state);
/// The kind of 3D that runs at the settings shown: Keys::kThreeDOff, kThreeDZBuffer or
/// kThreeDGeometry (3D Depth Off: Off; one kind only: that one; else 3D Conversion's).
int ThreeDKind(const SettingState& state);
/// True for the rows that tune the 3D (all under 3D Depth).
bool IsThreeDTuning(SettingId id);

} // namespace PSXR::VR::UI
