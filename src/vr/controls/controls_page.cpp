// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: after Boto VR's VrUi::OpenEditControls, UpdateListening and PadEdit's GetPadChips
// (f0bafa0d4d).

#include "vr/controls/controls_page.h"

#include <algorithm>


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

}  // namespace

UI::PadKind GetPadKind(In::PadFamily family)
{
  return family == In::PadFamily::Psp ? UI::PadKind::Psp : UI::PadKind::DualShock;
}

UI::PadLabels GetPadLabels(In::Profile profile, In::PadFamily family, const In::Bindings& bindings)
{
  using UI::PadControl;
  const UI::PadKind kind = GetPadKind(family);
  UI::PadLabels labels = UI::DefaultPadLabels(
      kind, profile == In::Profile::Quest ? UI::PadProfile::Quest : UI::PadProfile::Frame);
  const auto describe = [&](PadTarget t) {
    return In::DescribeBinding(profile, family, t, bindings[t]);
  };
  const bool psp = kind == UI::PadKind::Psp;
  labels[PadControl::Cross] = describe(PadTarget::Cross);
  labels[PadControl::Circle] = describe(PadTarget::Circle);
  labels[PadControl::Square] = describe(PadTarget::Square);
  labels[PadControl::Triangle] = describe(PadTarget::Triangle);
  if (psp && profile == In::Profile::Quest)
    labels[PadControl::DPad] = "Right Stick"; // pad_filter.cpp: the stick the left one isn't
  labels[psp ? PadControl::L : PadControl::L1] = describe(PadTarget::L1);
  labels[psp ? PadControl::R : PadControl::R1] = describe(PadTarget::R1);
  if (!psp)
  {
    labels[PadControl::L2] = describe(PadTarget::L2);
    labels[PadControl::R2] = describe(PadTarget::R2);
  }
  labels[PadControl::Select] = describe(PadTarget::Select);
  labels[PadControl::Start] = describe(PadTarget::Start);
  return labels;
}

PadPicture GetPadPicture(const SettingsStore& store, UI::Profile profile, UI::Console console,
                         const std::string& game)
{
  PadPicture picture;
  if (console != UI::Console::PS1 && console != UI::Console::PS2 && console != UI::Console::PSP)
    return picture;
  const In::Profile in = ToInput(profile);
  const In::PadFamily family = FamilyOf(console);
  picture.shown = true;
  picture.kind = GetPadKind(family);
  picture.labels = GetPadLabels(in, family, CurrentBindings(store, profile, console, game));
  return picture;
}

float GetPadPictureAspect()
{
  return 392.0f / 704.0f;
}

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

}  // namespace PSXR::VR::Controls
