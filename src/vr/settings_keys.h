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

// PSXR vr-menu: the rest of the settings table's keys (vr/menu/menu_settings.cpp has the rows;
// the numbers are the stored values).

/// Aspect Ratio, per game.
inline constexpr const char* kAspectRatio = "VR/aspect_ratio";
inline constexpr int kAspectAutomatic = 0;
inline constexpr int kAspectStandard = 1; ///< 4:3
inline constexpr int kAspectWide = 2;     ///< 16:9
inline constexpr int kAspectRatioDefault = kAspectAutomatic;

/// Face Buttons (Quest / XR Elite): Alternate puts Triangle on the right controller and Circle
/// on the left.
inline constexpr const char* kFaceButtons = "VR/face_buttons";
inline constexpr int kFaceByPosition = 0;
inline constexpr int kFaceAlternate = 1;
/// Shoulders (Quest / XR Elite): the triggers as L1/R1 (grips L2/R2) or as L2/R2 (grips L1/R1).
inline constexpr const char* kShoulders = "VR/shoulders";
inline constexpr int kShouldersL1R1 = 0;
inline constexpr int kShouldersL2R2 = 1;
/// Left Stick: Auto (the D-Pad while the game's pad is digital), Stick, D-Pad.
inline constexpr const char* kLeftStick = "VR/left_stick";
inline constexpr int kLeftStickAuto = 0;
inline constexpr int kLeftStickStick = 1;
inline constexpr int kLeftStickDPad = 2;

/// Share Buttons (global, on Edit Controls): a button pressed for a control is added to it
/// instead of swapped with the control that had it.
inline constexpr const char* kShareButtons = "VR/share_buttons";
inline constexpr bool kShareButtonsDefault = false;

/// Menu Pauses Game (global).
inline constexpr const char* kMenuPausesGame = "VR/menu_pauses_game";
inline constexpr bool kMenuPausesGameDefault = true;

/// Display: Stereo Screen or Immersive (no core has Immersive yet).
inline constexpr const char* kDisplay = "VR/display";
inline constexpr int kDisplayStereoScreen = 0;
inline constexpr int kDisplayImmersive = 1;
/// Geometry 3D (per game, PS2 only for now): the core draws the game once for each eye and the
/// Stereo Screen shows each eye its own picture (vr/stereo/stereo_screen.h). Off by default.
inline constexpr const char* kGeometry3D = "VR/geometry_3d";
inline constexpr bool kGeometry3DDefault = false;
/// Background (global): Black, Passthrough (where the runtime has it), Chroma Key.
inline constexpr const char* kBackground = "VR/background";
inline constexpr int kBackgroundBlack = 0;
inline constexpr int kBackgroundPassthrough = 1;
inline constexpr int kBackgroundChromaKey = 2;
/// Key Colour, while the Background is Chroma Key (global).
inline constexpr const char* kKeyColor = "VR/chroma_key_color";
inline constexpr int kKeyColorGreen = 0;
inline constexpr int kKeyColorBlue = 1;
inline constexpr int kKeyColorMagenta = 2;

// PSXR diorama: 2D games' layers (Azahar VR's rows and values; vr/diorama). Per game.
/// Layer Separation: 0 Off, 1..6 (Common::LayerDepth::kMaxLevel).
inline constexpr const char* kLayerSeparation = "VR/layer_separation";
inline constexpr int kLayerSeparationDefault = 0;
/// 3D Style: Stereo Screen or Diorama.
inline constexpr const char* kStereoStyle = "VR/stereo_style";
inline constexpr int kStereoStyleScreen = 0;
inline constexpr int kStereoStyleDiorama = 1;
inline constexpr int kStereoStyleDefault = kStereoStyleScreen;
/// Layer Thickness: Flat, Slices, Bas-Relief, Extruded (Common::Diorama::VolumeMode).
inline constexpr const char* kLayerThickness = "VR/layer_thickness";
inline constexpr int kLayerThicknessDefault = 3;
/// Shadows: Off, Soft, Strong.
inline constexpr const char* kDioramaShadows = "VR/diorama_shadows";
inline constexpr int kDioramaShadowsDefault = 0;
/// Auto Depth: Off, By Role.
inline constexpr const char* kAutoDepth = "VR/auto_depth";
inline constexpr int kAutoDepthDefault = 0;
/// Invert Depth.
inline constexpr const char* kInvertDepth = "VR/invert_depth";
inline constexpr bool kInvertDepthDefault = false;
/// Dominant Eye (Stereo Screen): Both Eyes, Left, Right (Common::LayerDepth::DominantEye).
inline constexpr const char* kDominantEye = "VR/dominant_eye";
inline constexpr int kDominantEyeDefault = 0;
/// Edge Fill (Stereo Screen), Azahar's values: 0 Stretch, 1 Crop, (2 Overscan: not offered, the
/// host has nothing beyond the game's picture), 3 Black.
inline constexpr const char* kEdgeFill = "VR/edge_fill";
inline constexpr int kEdgeFillStretch = 0;
inline constexpr int kEdgeFillCrop = 1;
inline constexpr int kEdgeFillBlack = 3;
inline constexpr int kEdgeFillDefault = kEdgeFillBlack;

} // namespace PSXR::VR::Keys
