// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Where Immersive's picture stands in the view where the core draws a window of its own (the PS2), as
// Azahar VR's Full modes place their screen: the middle of the view, a grip's height (per game) and the
// Immersive Offset (every game) turn it about the eye. The window is where the game's camera looks, so
// the camera turns with it: the core is handed a head turned that much more, and the projection layer
// carries the pose each picture was drawn for. So only the window moves and the world stays where it is.
// Also 3D Depth in Immersive, for every console: the eyes handed out that much closer together.

#pragma once

#include <string>

#include "frame_xr/immersive_layout.h"
#include "vr/core_frame.h"
#include "vr/settings_store.h"
#include "vr/xr_includes.h"

namespace PSXR::VR::ImmersiveWindow {

/// The game's own height of the window, degrees up from the middle of the view.
float PitchSetting(const SettingsStore& settings, const std::string& game);
FrameXr::Immersive::Layout::LensOffset OffsetSetting(const SettingsStore& settings);
void WriteOffset(SettingsStore& settings, const FrameXr::Immersive::Layout::LensOffset& offset);
/// The Immersive Offset row's value: "Right 1.5°, Up 0.5°", "None" (Azahar's menu_panel.cpp).
std::string OffsetText(const FrameXr::Immersive::Layout::LensOffset& offset);
bool OffsetSet(const FrameXr::Immersive::Layout::LensOffset& offset);
/// 3D Depth in Immersive, 0 to 100 % (Azahar's NaturalDepth: a game whose own 3D Depth is Off is
/// flat here too, until it has a value of its own for Immersive).
int DepthSetting(const SettingsStore& settings, const std::string& game);

/// What the eyes see, in the head's frame (Azahar's BothEyes), and half the distance between them.
FrameXr::Immersive::Layout::ViewFov ViewOf(const XrView eyes[2], float* half_ipd);

/// Where the head looks: between the eyes (canted displays turn each its own way).
XrQuaternionf HeadTurn(const XrView eyes[2]);

/// What the session does to the eyes it hands to the core.
struct EyesChange {
    XrQuaternionf turn{0, 0, 0, 1}; ///< the window's, in the head's frame
    float depth = 1.0f;             ///< the eyes' distance from each other, times this
    bool None() const {
        return turn.x == 0.0f && turn.y == 0.0f && turn.z == 0.0f && depth == 1.0f;
    }
};
XrQuaternionf Turn(const FrameXr::Immersive::Layout::ViewFov& view, float pitch_deg,
                   const FrameXr::Immersive::Layout::LensOffset& offset);
/// Eyes of displays that are turned apart (canted), as eyes that both look where the head does, with a field of view
/// around all their display shows. The cores draw both eyes with one camera direction, and the runtime turns the
/// picture into the display. Eyes that look the same way already stay as they are, bit for bit.
void MakeParallel(CoreFrame::EyeView eyes[2]);
/// Both eyes turned about the point between them, and closer together.
void Apply(const EyesChange& change, CoreFrame::EyeView eyes[2]);

/// Azahar's Fill View for a window that shows more of the world as it grows: the size and Horizontal
/// Scale that make it kFillAcrossShare as wide as what the eyes see. `lens`: the half width (tangent)
/// of the game's own picture. Vertical Scale stays.
FrameXr::Immersive::Layout::Filled Fill(float lens, const FrameXr::Immersive::Layout::ViewFov& view,
                                        float pitch_deg, int scale_y);

} // namespace PSXR::VR::ImmersiveWindow
