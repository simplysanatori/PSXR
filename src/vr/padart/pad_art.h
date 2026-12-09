// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// PSXR: copied from Boto VR Source/Core/VideoCommon/VR/FrameUI/PadArt.* (51cf92b46c): its interface;
// the label sets are assets/pads/pads.py's LABELS, the drawing a placeholder until the redrawn pads.

#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <vector>

#include "vr/menu/md3.h"

// The controller diagrams of the VR menu's Controls tab. For now DrawPad draws a placeholder (an
// outline, the pad's name and the list of "headset control: console button" lines); the real
// drawings drop into Plan (pad_art.cpp) later. No OpenXR here.
namespace PSXR::VR::UI
{
enum class PadKind
{
  DualShock,      // PS1 and PS2: the centre button is Analog
  DualShockHome,  // PS3: the centre button is the PS button
  Psp,
};

constexpr std::size_t NUM_PAD_KINDS = 3;

// The headset's controller profile: what presses each control. Quest and XR Elite share one.
enum class PadProfile
{
  Frame,
  Quest,
};

enum class PadControl
{
  Cross,
  Circle,
  Square,
  Triangle,
  L1,
  L2,
  R1,
  R2,
  L,  // PSP
  R,  // PSP
  Select,
  Start,
  DPad,
  LeftStick,
  RightStick,
  Nub,     // PSP analog stick
  Centre,  // DualShock: Analog (PS1, PS2) or PS Button (PS3)
  Home,    // PSP
  Count,
};

struct PadLabels
{
  std::array<std::string, static_cast<size_t>(PadControl::Count)> text;

  std::string& operator[](PadControl control) { return text[static_cast<size_t>(control)]; }
  const std::string& operator[](PadControl control) const
  {
    return text[static_cast<size_t>(control)];
  }
  bool operator==(const PadLabels&) const = default;
};

// Whether the pad has this control.
bool PadHasControl(PadKind kind, PadControl control);

// The console's name for a control ("Cross", "Left Stick and L3"); "" if the pad has none.
const char* PadActionOf(PadKind kind, PadControl control);

// What presses each control on this headset (pads.py LABELS): the callout's first half. Empty for
// controls the pad does not have.
PadLabels DefaultPadLabels(PadKind kind, PadProfile profile);

// Fits the diagram in `area` (dp), over what is there. A control with an empty label has no
// line. `highlight_control`: a PadControl (as int) drawn in the accent colour, -1 for none. Draw
// from one thread, as the kit.
void DrawPad(FrameXr::Menu::Kit* kit, FrameXr::Menu::Canvas* canvas,
             const FrameXr::Menu::Rect& area, PadKind kind, const PadLabels& labels,
             int highlight_control = -1);
}  // namespace PSXR::VR::UI
