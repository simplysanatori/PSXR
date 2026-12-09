// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Boto VR's VrUi::OpenEditControls, UpdateListening and its chips (VrUi.cpp, PadEdit.cpp,
// f0bafa0d4d) for PSXR's bindings: what the VR shell does for the Controls tab.

#pragma once

#include <string>
#include <vector>

#include "vr/input/bindings.h"
#include "vr/input/controls_edit.h"
#include "vr/menu/menu_controller.h"
#include "vr/settings_store.h"

// The Controls tab's half that needs the bindings: Global or Per-Game controls, Edit Controls'
// chips, the control that listens and what its answer writes to the store, the drawing with a
// line to each chip. The shell calls it from its thread (the XR pacing thread); no OpenXR here.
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

class ControlsPage
{
public:
  explicit ControlsPage(SettingsStore& store) : m_store(store) {}

  // After MenuController::Open: whose controls the tab shows.
  void Open(const UI::MenuContext& context, UI::MenuState* state);
  // An event of Edit Controls or of the controls' scope. True if it was one. `changed`: the table
  // PadFilter uses is another now.
  bool Handle(const UI::MenuEvent& event, UI::MenuState* state, bool* changed);
  bool IsListening() const { return m_edit.IsListening(); }
  // The store changed elsewhere (the Qt pages): the table and the scope again, unless a control
  // listens.
  void Refresh(UI::MenuState* state);
  // One frame while a control listens. `on_cancel`: the pointer is on Cancel. True when the
  // listening ended: the press was its answer (MenuController::SwallowPress). `changed` as above.
  bool Update(const In::ControllerState& controllers, float seconds, bool on_cancel,
              UI::MenuState* state, bool* changed);

  // VrMenu::DrawExtras::draw_pad: the pad with its callouts on the Controls tab, the pad with a
  // line to each chip on Edit Controls (`lit`: the chip whose line is in the accent colour).
  static void DrawPad(FrameXr::Menu::Kit* kit, FrameXr::Menu::Canvas* canvas,
                      const FrameXr::Menu::Rect& area, const UI::MenuState& state, int lit);

private:
  void Begin(UI::MenuState* state);
  void Show(UI::MenuState* state) const;
  bool Own(const UI::MenuState& state) const;

  SettingsStore& m_store;
  UI::MenuContext m_context;
  In::ControlsEdit m_edit;
};
}  // namespace PSXR::VR::Controls
