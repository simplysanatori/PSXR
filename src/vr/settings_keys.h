// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR VR: the keys the VR module reads from the settings store (vr/settings_store.h), with their
// defaults. Placeholders for the next lane's settings table, which takes Azahar VR's row names
// and choices (Screen Curve's Off and 15 to 90 degree steps, input/screen_rig.h kCurveStepsDeg);
// the stored values stay in these units.

#pragma once

namespace PSXR::VR::Keys {

/// Metres from the eyes to the screen's middle (Azahar's normal screen: 2 m ahead).
inline constexpr const char* kScreenDistance = "VR/screen_distance";
inline constexpr double kScreenDistanceDefault = 2.0;
/// The screen's height in metres (Azahar's top screen: 1 m at size 1); its width follows the
/// game's shape (CoreFrame::aspect).
inline constexpr const char* kScreenHeight = "VR/screen_height";
inline constexpr double kScreenHeightDefault = 1.0;
/// Metres the screen's middle sits above (+) or below (-) the eyes at the start.
inline constexpr const char* kScreenOffsetY = "VR/screen_offset_y";
inline constexpr double kScreenOffsetYDefault = 0.0;
/// Screen Curve: the angle the screen's width spans, in degrees (0 Off); a cylinder layer when
/// the runtime has XR_KHR_composition_layer_cylinder, else the screen stays flat.
inline constexpr const char* kScreenCurve = "VR/screen_curve";
inline constexpr int kScreenCurveDefault = 0;

} // namespace PSXR::VR::Keys
