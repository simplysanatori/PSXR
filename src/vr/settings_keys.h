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

// PSXR shell: the game folders the Games tab lists (PCSX2's own GameList keys, so its INI
// backend keeps them). One folder a line. Paths: the folder's own files; RecursivePaths: all
// below it too.
inline constexpr const char* kGameFolders = "GameList/Paths";
inline constexpr const char* kGameFoldersRecursive = "GameList/RecursivePaths";

// PSXR shaders: Azahar VR's Shader rows (vr/post), per game, every console. The stored Shader
// values are Azahar's ids (vr/post/post_shaders.h PostShaderId).
inline constexpr const char* kShader = "VR/shader";
inline constexpr int kShaderDefault = 0; ///< Off
/// Shader Strength, percent.
inline constexpr const char* kShaderStrength = "VR/shader_strength";
inline constexpr double kShaderStrengthDefault = 100.0;
/// CRT Curvature, percent (the CRTs only).
inline constexpr const char* kCrtCurvature = "VR/crt_curvature";
inline constexpr double kCrtCurvatureDefault = 50.0;
/// Custom Shader: the file's name in the shader folders (vr/post/shader_files.h); a string.
inline constexpr const char* kCustomShader = "VR/custom_shader";

// PSXR super resolution: Azahar VR's Super Resolution rows (vr/post/super_res.h), per game, every
// console. The stored values are Azahar's (SuperResMode: 0 Off, 1 AMD CAS, 2 SGSR 1, 3 SGSR 2).
inline constexpr const char* kSuperResolution = "VR/super_resolution";
inline constexpr int kSuperResolutionDefault = 0; ///< Off
/// Sharpness, percent (Azahar's vr_super_resolution_sharpness).
inline constexpr const char* kSuperResolutionSharpness = "VR/super_resolution_sharpness";
inline constexpr double kSuperResolutionSharpnessDefault = 75.0;

// PSXR frame gen: Azahar VR's Frame Generation rows (vr/framegen), per game, every console. The
// stored values are Azahar's (vr_frame_gen: 0 Off, 1 2x, 2 3x, 3 60, 4 90, 5 120 FPS).
inline constexpr const char* kFrameGen = "VR/frame_gen";
inline constexpr int kFrameGenDefault = 0; ///< Off
/// Flow Scale, percent, 25..100 (Azahar's vr_frame_gen_flow).
inline constexpr const char* kFrameGenFlow = "VR/frame_gen_flow";
inline constexpr double kFrameGenFlowDefault = 75.0;

} // namespace PSXR::VR::Keys
