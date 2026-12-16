// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Boto VR's VrUi::OpenEditControls, UpdateListening and its chips (VrUi.cpp, PadEdit.cpp,
// f0bafa0d4d) for PSXR's bindings: what the VR shell does for the Controls tab.

#pragma once

#include <string>
#include <vector>

#include "vr/input/bindings.h"
#include "vr/input/controls_edit.h"
#include "frame_xr/menu/md3.h"
#include "vr/menu/menu_settings.h"
#include "vr/settings_store.h"

// The Controls tab's half that needs the bindings: the table PadFilter uses, Edit Controls'
// chips' places. PSXR next: the VR menu's Controls page (the ControlsPage class) went with PSXR's
// old menu; Edit Controls in VR comes back on Azahar VR's shared menu (PLAN-2 step 3).
namespace PSXR::VR::Controls
{
namespace In = PSXR::VR::Input;

In::Profile ToInput(UI::Profile profile);
In::PadFamily FamilyOf(UI::Console console);

// The table PadFilter uses for the game (its own, or the global one, or CONTROLS.md's).
In::Bindings CurrentBindings(const SettingsStore& store, UI::Profile profile, UI::Console console,
                             const std::string& game);

// Where Edit Controls' chips go around the drawing (left and right columns, as Boto VR's), in
// the order of `GetTargets`'s sides, and the drawing's room between them.
struct ChipPlace
{
  In::PadTarget target = In::PadTarget::None;
  FrameXr::Menu::Rect rect;
  float x = 0.0f;  // where the line from the control ends
  float y = 0.0f;
};
std::vector<ChipPlace> GetChipPlaces(In::PadFamily family, const FrameXr::Menu::Rect& area);
FrameXr::Menu::Rect GetArtArea(const FrameXr::Menu::Rect& area);
// "PS2 controller", "PSP".
std::string GetPadName(UI::Console console);

}  // namespace PSXR::VR::Controls
