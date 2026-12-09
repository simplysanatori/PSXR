// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// PSXR: copied from Boto VR Source/Core/VideoCommon/VR/FrameUI/PadArt.* (51cf92b46c): its interface;
// the label sets are assets/pads/pads.py's LABELS, the drawing a placeholder until the redrawn pads.

#include "vr/padart/pad_art.h"

#include <string_view>
#include <algorithm>

namespace PSXR::VR::UI
{
namespace
{
using namespace FrameXr::Menu;

// Where the real drawings go: per kind, the drawing's bounds and where each control's callout
// starts (Boto's Plan and Anchor). Empty for now.
struct Plan
{
};

constexpr PadControl ALL[] = {
    PadControl::Cross,     PadControl::Circle, PadControl::Square, PadControl::Triangle,
    PadControl::L1,        PadControl::L2,     PadControl::R1,     PadControl::R2,
    PadControl::L,         PadControl::R,      PadControl::Select, PadControl::Start,
    PadControl::DPad,      PadControl::LeftStick, PadControl::RightStick, PadControl::Nub,
    PadControl::Centre,    PadControl::Home,
};

const char* NameOf(PadKind kind)
{
  switch (kind)
  {
  case PadKind::DualShock:
    return "PS1, PS2 pad";
  case PadKind::DualShockHome:
    return "PS3 pad";
  case PadKind::Psp:
    break;
  }
  return "PSP pad";
}
}  // namespace

bool PadHasControl(PadKind kind, PadControl control)
{
  switch (control)
  {
  case PadControl::L:
  case PadControl::R:
  case PadControl::Nub:
  case PadControl::Home:
    return kind == PadKind::Psp;
  case PadControl::L1:
  case PadControl::L2:
  case PadControl::R1:
  case PadControl::R2:
  case PadControl::LeftStick:
  case PadControl::RightStick:
  case PadControl::Centre:
    return kind != PadKind::Psp;
  case PadControl::Count:
    return false;
  default:
    return true;
  }
}

const char* PadActionOf(PadKind kind, PadControl control)
{
  if (!PadHasControl(kind, control))
    return "";
  switch (control)
  {
  case PadControl::Cross:
    return "Cross";
  case PadControl::Circle:
    return "Circle";
  case PadControl::Square:
    return "Square";
  case PadControl::Triangle:
    return "Triangle";
  case PadControl::L1:
    return "L1";
  case PadControl::L2:
    return "L2";
  case PadControl::R1:
    return "R1";
  case PadControl::R2:
    return "R2";
  case PadControl::L:
    return "L";
  case PadControl::R:
    return "R";
  case PadControl::Select:
    return "Select";
  case PadControl::Start:
    return "Start";
  case PadControl::DPad:
    return "D-Pad";
  case PadControl::LeftStick:
    return "Left Stick and L3";
  case PadControl::RightStick:
    return "Right Stick and R3";
  case PadControl::Nub:
    return "Analog Stick";
  case PadControl::Centre:
    return kind == PadKind::DualShockHome ? "PS Button" : "Analog";
  case PadControl::Home:
    return "Home";
  case PadControl::Count:
    break;
  }
  return "";
}

// pads.py LABELS, string for string.
PadLabels DefaultPadLabels(PadKind kind, PadProfile profile)
{
  using enum PadControl;
  PadLabels labels;
  const bool quest = profile == PadProfile::Quest;
  labels[Cross] = "A";
  labels[Circle] = "B";
  labels[Square] = "X";
  labels[Triangle] = "Y";
  labels[DPad] = quest ? "Left Stick (D-Pad mode)" : "D-Pad";
  labels[Start] = "Menu";
  if (kind == PadKind::Psp)
  {
    labels[L] = quest ? "Left Trigger" : "Left Bumper";
    labels[R] = quest ? "Right Trigger" : "Right Bumper";
    labels[Nub] = "Left Stick";
    labels[Select] = quest ? "Right Stick click" : "View";
    labels[Home] = "VR Menu";
    return labels;
  }
  labels[L1] = quest ? "Left Trigger" : "Left Bumper";
  labels[R1] = quest ? "Right Trigger" : "Right Bumper";
  labels[L2] = quest ? "Left Grip" : "Left Trigger";
  labels[R2] = quest ? "Right Grip" : "Right Trigger";
  labels[LeftStick] = "Left Stick";
  labels[RightStick] = "Right Stick";
  labels[Select] = quest ? "Menu then A" : "View";
  labels[Centre] = "VR Menu";
  return labels;
}

void DrawPad(Kit* kit, Canvas* canvas, const Rect& area, PadKind kind, const PadLabels& labels,
             int highlight_control)
{
  kit->Begin(*canvas);
  // The size the real drawing will take.
  const Rect box{area.x0 + 8.0f, area.y0 + 8.0f, area.x1 - 8.0f, area.y1 - 8.0f};
  kit->Stroke(box, 24.0f, 1.5f, Tok::kOutline);
  kit->TextMid(box.Cx(), box.y0 + 28.0f, Type::Title, Tok::kOnSurface, NameOf(kind), 1);

  std::vector<PadControl> rows;
  for (const PadControl control : ALL)
  {
    if (PadHasControl(kind, control) && !labels[control].empty())
      rows.push_back(control);
  }
  const float pitch = 24.0f;
  const float top = box.y0 + 64.0f;
  const std::size_t per_column = std::max<std::size_t>(1, (rows.size() + 1) / 2);
  const float column_w = (box.W() - 48.0f) * 0.5f;
  for (std::size_t i = 0; i < rows.size(); ++i)
  {
    const std::size_t column = i / per_column;
    if (column > 1)
      break;
    const PadControl control = rows[i];
    const float x = box.x0 + 24.0f + static_cast<float>(column) * (column_w + 0.0f);
    const float y = top + static_cast<float>(i % per_column) * pitch;
    const bool lit = static_cast<int>(control) == highlight_control;
    const std::string action = PadActionOf(kind, control);
    const std::string key = kit->Fit(Type::RailLabel, labels[control], column_w - 16.0f - kit->TextWidth(Type::RailLabel, ": " + action));
    const std::string head = key + ": ";
    kit->TextMid(x, y, Type::RailLabel, lit ? Tok::kPrimary : Tok::kOnSurfaceVariant, head);
    kit->TextMid(x + kit->TextWidth(Type::RailLabel, head), y, Type::RailLabel,
                 lit ? Tok::kPrimary : Tok::kOnSurface, action);
  }
}
}  // namespace PSXR::VR::UI
