// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// PSXR: copied from Boto VR Source/Core/VideoCommon/VR/FrameUI/PadArt.* (51cf92b46c): its interface;
// the label sets are assets/pads/pads.py's LABELS.
// PSXR: pads ported from assets/pads/pads.py.

#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "frame_xr/menu/md3.h"

// The controller diagrams of the VR menu's Controls tab: the DualShock and the PSP-1000 as
// pads.py draws them, with a "headset control: console button" callout per control. No OpenXR here.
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

// The drawing's size in DrawPad's layout: dp a unit of its outline (the DualShock is 162 units
// wide, the PSP 174).
float PadScale(FrameXr::Menu::Kit* kit, const FrameXr::Menu::Rect& area, PadKind kind,
               const PadLabels& labels);

// A line from a control to a point (dp).
struct PadLink
{
  PadControl control = PadControl::Count;
  float x = 0, y = 0;
  // Of the D-Pad: the dot moves to the arm that way, as it is drawn.
  float arm_x = 0, arm_y = 0;
  // In the accent colour, else in the outline colour.
  bool lit = false;
  // PSXR next-controls: straight to its point, past the control's bend (Edit Controls' row under
  // the drawing).
  bool straight = false;
};

// The drawing alone fitted in `area`, no labels, then the links (Boto VR's DrawPadArt).
void DrawPadLinks(FrameXr::Menu::Kit* kit, FrameXr::Menu::Canvas* canvas,
                  const FrameXr::Menu::Rect& area, PadKind kind, const std::vector<PadLink>& links);

// PSXR next-controls: Edit Controls (vr/shared_menu/menu_edit.cpp). Where DrawPadLinks puts the
// drawing in `area`, and where a control's line starts in that box (dp; the D-Pad's arm as PadLink
// has it).
FrameXr::Menu::Rect PadDrawingBox(const FrameXr::Menu::Rect& area, PadKind kind);
std::pair<float, float> PadControlPoint(const FrameXr::Menu::Rect& box, PadKind kind,
                                        PadControl control, float arm_x = 0, float arm_y = 0);

// pads.py --check for DrawPad's layout in `area` on a picture `canvas` (both dp): lines that
// cross, labels that overlap, leave the picture, touch the body or are shortened, lines that run
// over a face button they do not point at. Empty when all is fine.
std::vector<std::string> CheckPadLayout(FrameXr::Menu::Kit* kit, const FrameXr::Menu::Rect& area,
                                        const FrameXr::Menu::Rect& canvas, PadKind kind,
                                        const PadLabels& labels);
}  // namespace PSXR::VR::UI
