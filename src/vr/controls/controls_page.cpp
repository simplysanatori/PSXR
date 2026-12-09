// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: after Boto VR's VrUi::OpenEditControls, UpdateListening and PadEdit's GetPadChips
// (f0bafa0d4d).

#include "vr/controls/controls_page.h"

#include <algorithm>

#include "vr/padart/pad_art.h"
#include "vr/settings_keys.h"

namespace PSXR::VR::Controls
{
namespace
{
using FrameXr::Menu::Rect;
using In::PadTarget;

constexpr float CHIP_W = 136.0f;
constexpr float CHIP_H = 42.0f;
constexpr float CHIP_GAP = 6.0f;
constexpr float ART_GAP = 16.0f;

struct Sides
{
  std::vector<PadTarget> left;
  std::vector<PadTarget> right;
};

// Each side top to bottom, about as high as its control on the drawing.
const Sides& GetSides(In::PadFamily family)
{
  using enum PadTarget;
  static const Sides dualshock{{L2, L1, Select, Up, Left, Right, Down, L3},
                               {R2, R1, Start, Triangle, Circle, Square, Cross, R3}};
  static const Sides psp{{L1, Up, Left, Right, Down},
                         {R1, Triangle, Circle, Square, Cross, Select, Start}};
  return family == In::PadFamily::Psp ? psp : dualshock;
}

UI::PadKind KindOf(UI::Console console)
{
  return console == UI::Console::PSP ? UI::PadKind::Psp : UI::PadKind::DualShock;
}

// The control of the drawing a target's line starts at, and for the D-Pad the arm.
UI::PadLink LinkOf(PadTarget target, bool psp, float x, float y)
{
  using UI::PadControl;
  UI::PadLink link;
  link.x = x;
  link.y = y;
  switch (target)
  {
  case PadTarget::Cross:
    link.control = PadControl::Cross;
    break;
  case PadTarget::Circle:
    link.control = PadControl::Circle;
    break;
  case PadTarget::Square:
    link.control = PadControl::Square;
    break;
  case PadTarget::Triangle:
    link.control = PadControl::Triangle;
    break;
  case PadTarget::L1:
    link.control = psp ? PadControl::L : PadControl::L1;
    break;
  case PadTarget::R1:
    link.control = psp ? PadControl::R : PadControl::R1;
    break;
  case PadTarget::L2:
    link.control = PadControl::L2;
    break;
  case PadTarget::R2:
    link.control = PadControl::R2;
    break;
  case PadTarget::L3:
    link.control = PadControl::LeftStick;
    break;
  case PadTarget::R3:
    link.control = PadControl::RightStick;
    break;
  case PadTarget::Select:
    link.control = PadControl::Select;
    break;
  case PadTarget::Start:
    link.control = PadControl::Start;
    break;
  case PadTarget::Up:
  case PadTarget::Down:
  case PadTarget::Left:
  case PadTarget::Right:
    link.control = PadControl::DPad;
    link.arm_x = target == PadTarget::Left ? -1.0f : target == PadTarget::Right ? 1.0f : 0.0f;
    link.arm_y = target == PadTarget::Up ? -1.0f : target == PadTarget::Down ? 1.0f : 0.0f;
    break;
  case PadTarget::None:
  case PadTarget::Count:
    break;
  }
  return link;
}

const UI::MenuEditChip* FindChip(const UI::MenuState& state, PadTarget target)
{
  const auto it = std::ranges::find(state.edit.chips, static_cast<int>(target),
                                    &UI::MenuEditChip::target);
  return it != state.edit.chips.end() ? &*it : nullptr;
}

// The callouts of the Controls tab: what the table has on each control.
UI::PadLabels LabelsOf(const UI::MenuState& state, UI::PadKind kind)
{
  using UI::PadControl;
  const UI::PadProfile profile = state.settings.profile == UI::Profile::Quest ?
                                     UI::PadProfile::Quest :
                                     UI::PadProfile::Frame;
  UI::PadLabels labels = UI::DefaultPadLabels(kind, profile);
  if (state.edit.chips.empty())
    return labels;
  const bool psp = kind == UI::PadKind::Psp;
  for (const UI::MenuEditChip& chip : state.edit.chips)
  {
    const auto target = static_cast<PadTarget>(chip.target);
    if (target == PadTarget::L3 || target == PadTarget::R3 || target == PadTarget::Up ||
        target == PadTarget::Down || target == PadTarget::Left || target == PadTarget::Right)
    {
      continue;  // the sticks keep their names; the D-Pad is below
    }
    const UI::PadLink link = LinkOf(target, psp, 0.0f, 0.0f);
    if (UI::PadHasControl(kind, link.control))
      labels[link.control] = chip.binding;
  }
  // The D-Pad: its own buttons, the left stick in D-Pad mode, or anything else.
  const UI::MenuEditChip* dirs[] = {FindChip(state, PadTarget::Up), FindChip(state, PadTarget::Down),
                                    FindChip(state, PadTarget::Left),
                                    FindChip(state, PadTarget::Right)};
  static constexpr const char* OWN[] = {"D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right"};
  bool own = true;
  bool same = true;
  for (int i = 0; i < 4; ++i)
  {
    own = own && dirs[i] && dirs[i]->binding == OWN[i];
    same = same && dirs[i] && dirs[0] && dirs[i]->binding == dirs[0]->binding;
  }
  if (own)
    labels[PadControl::DPad] = "D-Pad";
  else if (same && dirs[0])
    labels[PadControl::DPad] = dirs[0]->binding;
  else
    labels[PadControl::DPad] = "Custom";
  return labels;
}
}  // namespace

In::Profile ToInput(UI::Profile profile)
{
  return profile == UI::Profile::Quest ? In::Profile::Quest : In::Profile::Frame;
}

In::PadFamily FamilyOf(UI::Console console)
{
  return console == UI::Console::PSP ? In::PadFamily::Psp : In::PadFamily::DualShock;
}

In::Bindings CurrentBindings(const SettingsStore& store, UI::Profile profile, UI::Console console,
                             const std::string& game)
{
  return In::ReadBindings(store, ToInput(profile), FamilyOf(console), game).bindings;
}

std::vector<ChipPlace> GetChipPlaces(In::PadFamily family, const Rect& area)
{
  const Sides& sides = GetSides(family);
  std::vector<ChipPlace> chips;
  for (const bool left : {true, false})
  {
    const std::vector<PadTarget>& targets = left ? sides.left : sides.right;
    const auto count = static_cast<float>(targets.size());
    const float pitch = std::min(CHIP_H + CHIP_GAP, area.H() / count);
    const float x = left ? area.x0 : area.x1 - CHIP_W;
    float y = area.Cy() - (count * pitch - (pitch - CHIP_H)) * 0.5f;
    for (const PadTarget target : targets)
    {
      const Rect rect{x, y, x + CHIP_W, y + CHIP_H};
      chips.push_back({target, rect, left ? rect.x1 : rect.x0, rect.Cy()});
      y += pitch;
    }
  }
  return chips;
}

Rect GetArtArea(const Rect& area)
{
  return {area.x0 + CHIP_W + ART_GAP, area.y0, area.x1 - CHIP_W - ART_GAP, area.y1};
}

std::string GetPadName(UI::Console console)
{
  switch (console)
  {
  case UI::Console::PS1:
    return "PS1 controller";
  case UI::Console::PSP:
    return "PSP";
  case UI::Console::PS2:
  case UI::Console::None:
    break;
  }
  return "PS2 controller";
}

bool ControlsPage::Own(const UI::MenuState& state) const
{
  return state.pad_scope == UI::Scope::PerGame && !m_context.game.empty();
}

void ControlsPage::Open(const UI::MenuContext& context, UI::MenuState* state)
{
  m_context = context;
  state->pad_scope = In::HasOwnBindings(m_store, context.game) ? UI::Scope::PerGame :
                                                                  UI::Scope::Global;
  Begin(state);
}

void ControlsPage::Refresh(UI::MenuState* state)
{
  if (m_edit.IsListening())
    return;
  state->pad_scope = In::HasOwnBindings(m_store, m_context.game) ? UI::Scope::PerGame :
                                                                    UI::Scope::Global;
  Begin(state);
}

void ControlsPage::Begin(UI::MenuState* state)
{
  const In::Profile profile = ToInput(m_context.profile);
  const In::PadFamily family = FamilyOf(m_context.console);
  // Per-Game shows the game's own table; Global the one for every game.
  const std::string game = Own(*state) ? m_context.game : std::string();
  m_edit.Begin(profile, family, In::ReadBindings(m_store, profile, family, game).bindings);
  Show(state);
}

void ControlsPage::Show(UI::MenuState* state) const
{
  const In::Profile profile = m_edit.GetProfile();
  const In::PadFamily family = m_edit.GetFamily();
  UI::MenuEditView& view = state->edit;
  view.chips.clear();
  view.listening = -1;
  for (const ChipPlace& place : GetChipPlaces(family, UI::VrMenu::GetEditArea()))
  {
    UI::MenuEditChip chip;
    chip.target = static_cast<int>(place.target);
    chip.name = In::GetTargetName(family, place.target);
    chip.binding =
        In::DescribeBinding(profile, family, place.target, m_edit.GetBindings()[place.target]);
    chip.rect = place.rect;
    chip.x = place.x;
    chip.y = place.y;
    if (place.target == m_edit.GetListening())
      view.listening = static_cast<int>(view.chips.size());
    view.chips.push_back(std::move(chip));
  }
  view.prompt = In::GetPrompt(m_edit);
  view.pad_name = GetPadName(m_context.console);
}

bool ControlsPage::Handle(const UI::MenuEvent& event, UI::MenuState* state, bool* changed)
{
  const In::Profile profile = m_edit.GetProfile();
  const In::PadFamily family = m_edit.GetFamily();
  switch (event.action)
  {
  case UI::MenuAction::EditControls:
    Begin(state);
    return true;
  case UI::MenuAction::EditChip:
    if (event.index >= 0 && event.index < static_cast<int>(state->edit.chips.size()))
    {
      m_edit.SetShareButtons(
          m_store.GetBool(Keys::kShareButtons, Keys::kShareButtonsDefault));
      m_edit.Choose(static_cast<PadTarget>(state->edit.chips[static_cast<std::size_t>(event.index)].target));
      Show(state);
    }
    return true;
  case UI::MenuAction::EditCancel:
    m_edit.Cancel();
    Show(state);
    return true;
  case UI::MenuAction::EditReset:
    m_edit.Cancel();
    In::ResetBindings(m_store, profile, family, Own(*state), m_context.game);
    Begin(state);
    *changed = true;
    return true;
  case UI::MenuAction::PadScope:
    // Per-Game: the game gets a copy of the global controls; Global: its own go.
    In::SetOwnBindings(m_store, event.index == 1, m_context.game);
    Begin(state);
    *changed = true;
    return true;
  default:
    break;
  }
  return false;
}

bool ControlsPage::Update(const In::ControllerState& controllers, float seconds, bool on_cancel,
                          UI::MenuState* state, bool* changed)
{
  if (!m_edit.IsListening())
    return false;
  // Off or on as the row is now (the Qt page may change it).
  m_edit.SetShareButtons(m_store.GetBool(Keys::kShareButtons, Keys::kShareButtonsDefault));
  const In::ControlsEdit::Event event = m_edit.Update(controllers, seconds, on_cancel);
  if (event == In::ControlsEdit::Event::Changed && !m_edit.TakeChanges().empty())
  {
    In::WriteBindings(m_store, m_edit.GetProfile(), m_edit.GetFamily(), m_edit.GetBindings(),
                      Own(*state), m_context.game);
    *changed = true;
  }
  Show(state);
  return event != In::ControlsEdit::Event::None;
}

void ControlsPage::DrawPad(FrameXr::Menu::Kit* kit, FrameXr::Menu::Canvas* canvas,
                           const Rect& area, const UI::MenuState& state, int lit)
{
  const UI::PadKind kind = KindOf(state.settings.console);
  if (state.page != UI::MenuPage::EditControls)
  {
    UI::DrawPad(kit, canvas, area, kind, LabelsOf(state, kind));
    return;
  }
  std::vector<UI::PadLink> links;
  const bool psp = kind == UI::PadKind::Psp;
  for (std::size_t i = 0; i < state.edit.chips.size(); ++i)
  {
    const UI::MenuEditChip& chip = state.edit.chips[i];
    UI::PadLink link = LinkOf(static_cast<PadTarget>(chip.target), psp, chip.x, chip.y);
    link.lit = static_cast<int>(i) == lit;
    if (UI::PadHasControl(kind, link.control))
      links.push_back(link);
  }
  // The lit one last, over the others.
  std::ranges::stable_partition(links, [](const UI::PadLink& l) { return !l.lit; });
  UI::DrawPadLinks(kit, canvas, GetArtArea(area), kind, links);
}
}  // namespace PSXR::VR::Controls
