// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR VR: the keys the VR module reads from the settings store (vr/settings_store.h), with their
// defaults. Placeholders for the next lane's settings table, which takes Azahar VR's row names
// and choices (Screen Curve's Off and 15 to 90 degree steps, input/screen_rig.h kCurveStepsDeg);
// the stored values stay in these units.

#pragma once

#include "vr/platform.h"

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

/// PSXR next-picture: Black Frame Insertion (per game, off: Azahar's vr_motion_clarity_normal, its
/// Graphics row): each game picture on one display refresh, a black backing on the others, at 120 Hz
/// (vr_shared frame_xr/motion_clarity.h). Not with Immersive or the Diorama (a projection layer).
inline constexpr const char* kMotionClarityNormal = "VR/motion_clarity_normal";
inline constexpr bool kMotionClarityNormalDefault = false;

/// PSXR next-picture: Use All CPU Cores (global, on: Azahar's vr_use_all_cpu_cores). Shown only
/// where the session gave fewer CPUs than are online (the Frame's SteamOS: 0-4); every thread
/// then runs on all of them, or on the session's (vr_shared common/cpu_affinity.h).
inline constexpr const char* kUseAllCpuCores = "VR/use_all_cpu_cores";
inline constexpr bool kUseAllCpuCoresDefault = true;

/// Menu Pauses Game (global).
inline constexpr const char* kMenuPausesGame = "VR/menu_pauses_game";
inline constexpr bool kMenuPausesGameDefault = true;

/// PSXR covers: Download Game Covers (global, off: Azahar's), Settings, General, Games.
inline constexpr const char* kDownloadGameCovers = "VR/download_game_covers";
inline constexpr bool kDownloadGameCoversDefault = false;

/// PSXR audio (vr/audio): Volume 0..100, Mute, Fast Forward Audio (sped_up, normal_pitch, muted;
/// Azahar VR's choices and default). No menu rows yet: --vr-set or the INI.
inline constexpr const char* kAudioVolume = "VR/audio_volume";
inline constexpr int kAudioVolumeDefault = 100;
inline constexpr const char* kAudioMute = "VR/audio_mute";
inline constexpr bool kAudioMuteDefault = false;
inline constexpr const char* kFastForwardAudio = "VR/fast_forward_audio";
inline constexpr const char* kFastForwardAudioDefault = "normal_pitch";
/// PSXR next-rows: Fast Forward Speed in percent (Azahar VR's turbo_limit choices: 150, 200, 300,
/// 400; its default 200). Global.
inline constexpr const char* kFastForwardSpeed = "VR/fast_forward_speed";
inline constexpr int kFastForwardSpeedDefault = 200;
/// PSXR next-controls: Azahar VR's Saves rows (vr/shell/autosave.h), per game: Autosave off,
/// Every 5 minutes (1, 2, 5, 10, 15), Keep 3 (1 to 10).
inline constexpr const char* kAutosave = "VR/autosave";
inline constexpr bool kAutosaveDefault = false;
inline constexpr const char* kAutosaveEvery = "VR/autosave_every";
inline constexpr int kAutosaveEveryDefault = 5;
inline constexpr const char* kAutosaveKeep = "VR/autosave_keep";
inline constexpr int kAutosaveKeepDefault = 3;

/// Display: Stereo Screen or Immersive, before Immersive Mode (owner 2026-12-09): read once and
/// moved to kImmersiveMode (vr/stereo/stereo_screen.h); no row writes it any more.
inline constexpr const char* kDisplay = "VR/display";
inline constexpr int kDisplayStereoScreen = 0;
inline constexpr int kDisplayImmersive = 1;
/// Geometry 3D's switch before 3D Conversion (PS2): read while a game or the global value has no
/// 3D Conversion of its own; no row writes it any more.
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

// PSXR host3d: the 3D rows (vr/menu/menu_settings_3d.cpp, vr/stereo/stereo_screen.h), per game,
// Azahar VR's ranges and defaults.
/// 3D Conversion: Off, Z-Buffer 3D (the host shifts the picture by its depth), Geometry 3D (the
/// core draws each eye). Azahar's vr_synthetic_3d values. Until it is set, Geometry 3D's old
/// switch (kGeometry3D) is read.
inline constexpr const char* kThreeDConversion = "VR/3d_conversion";
inline constexpr int kThreeDOff = 0;
inline constexpr int kThreeDZBuffer = 1;
inline constexpr int kThreeDGeometry = 2;
/// Geometry 3D: what 3D Depth turns on where the core has both kinds.
inline constexpr int kThreeDConversionDefault = kThreeDGeometry;
/// The kind 3D Conversion had before it was turned Off (absent: the default): what 3D Depth turns on
/// again when it goes above 0 (menu_settings_3d.h AfterThreeDWrite). Per game or global, as the row.
inline constexpr const char* kThreeDConversionLast = "VR/3d_conversion_last";
/// Game Type, per game only (PS1): which 3D rows and modes the game gets. Auto: 3D once the core has
/// seen enough of it (<prefix>_has_3d, _known_3d); 2D: its layers, whatever the core sees; 3D: 3D
/// Conversion and Immersive, never the layers. The core is told (<prefix>_game_type).
inline constexpr const char* kGameType = "VR/game_type";
inline constexpr int kGameTypeAuto = 0;
inline constexpr int kGameType2D = 1;
inline constexpr int kGameType3D = 2;
/// Per game only: the core has drawn this game in 3D once. Its 3D rows then stay on the menu in
/// 2D scenes too (videos, title screens).
/// The name is new (2026-12-22): VR/seen_3d was also set for 2D games with a few 3D pieces
/// (Castlevania); stereo_screen.cpp drops it.
inline constexpr const char* kSeen3D = "VR/game_is_3d";
inline constexpr const char* kSeen3DOld = "VR/seen_3d";
/// 3D Depth, 0..100 (Azahar's factor_3d: 100 = 2.2% of the picture's width per eye); 0 is Off,
/// plain 2D. 50 by default, Azahar's: 3D on (owner, 2026-12-09).
inline constexpr const char* kThreeDDepth = "VR/3d_depth";
inline constexpr int kThreeDDepthDefault = 50;
/// The 3D Depth a game gets from Geometry 3D's old switch.
inline constexpr int kThreeDDepthOn = 50;
/// Immersive Mode, per game: the head moves the game's camera (a core that has it for the game).
inline constexpr const char* kImmersiveMode = "VR/immersive_mode";
inline constexpr bool kImmersiveModeDefault = false;
/// PSXR next-scale: Azahar VR's World Scale, per game: how big the game world feels in Immersive,
/// percent (10..400, Azahar's kWorldScaleStops on the row; the grip keeps an exact value). 100 is
/// the game's own scale; more makes the world bigger (fewer game units a metre). The cores read it
/// eased (vr/stereo/world_scale.h, PSXR_GET_WORLD_SCALE), else from <prefix>_world_scale.
inline constexpr const char* kWorldScale = "VR/world_scale";
inline constexpr double kWorldScaleDefault = 100.0;
/// Azahar VR's Screen Size in its Full modes, per game: a grip and its stick sideways in Immersive
/// (0.6..2.5 times the game's own picture; no row, as Azahar). And its Horizontal and Vertical Scale,
/// percent (-100..100 in steps of 5): the rows, and both grips with the D-pad. For a game that draws a
/// window of its own (vr/stereo/lens_scale.h).
inline constexpr const char* kImmersiveSize = "VR/immersive_size";
inline constexpr double kImmersiveSizeDefault = 1.0;
inline constexpr const char* kImmersiveScaleX = "VR/immersive_scale_x";
inline constexpr const char* kImmersiveScaleY = "VR/immersive_scale_y";
inline constexpr double kImmersiveScaleDefault = 0.0;
/// And where that window stands in the view (vr/stereo/immersive_window.h): its height, degrees up from
/// the middle of the view (a grip and the hand, per game; no row, as Azahar), and Azahar's Immersive
/// Offset, degrees right and up in every game (a grip and the D-pad; the Position tab resets it).
inline constexpr const char* kImmersivePitch = "VR/immersive_pitch";
inline constexpr double kImmersivePitchDefault = 0.0;
inline constexpr const char* kImmersiveOffsetX = "VR/immersive_offset_x";
inline constexpr const char* kImmersiveOffsetY = "VR/immersive_offset_y";
/// Azahar VR's 3D Depth of its Full modes, per game, 0..100 %: 100 is the eyes' own distance.
inline constexpr const char* kImmersiveDepth = "VR/immersive_depth";
inline constexpr int kImmersiveDepthDefault = 100;
/// PSXR n-immersive: Azahar VR's Camera Pullback (its row says Camera Distance), per game: how far back
/// Immersive's camera sits from the game's own along its axis, centimetres at the game's World Scale
/// (-100 forward .. 300 back). Sent as <prefix>_camera_pullback; the core eases it.
inline constexpr const char* kCameraPullback = "VR/camera_pullback";
inline constexpr double kCameraPullbackDefault = 0.0;
inline constexpr double kCameraPullbackMin = -100.0;
inline constexpr double kCameraPullbackMax = 300.0;
/// PSXR n-immersive: Azahar VR's HUD Spacing, per game: the HUD's distance from the middle of the view
/// in Immersive, percent of the game's own (0..150; vr_shared/video_core/vr_hud_spacing.h). Sent as
/// <prefix>_hud_spacing_x and _y.
inline constexpr const char* kHudSpacingX = "VR/hud_spacing_x";
inline constexpr const char* kHudSpacingY = "VR/hud_spacing_y";
inline constexpr double kHudSpacingDefault = 100.0;
/// Internal Resolution, per console and per game (the global value, each game's own over it): the
/// core's multiple of the console's own resolution, as Azahar VR's resolution_factor (no Auto).
/// The menu lane's rows write them; StereoScreen sends them to the cores (PS1
/// psxr_ps1_resolution_scale, PSP ppsspp_internal_resolution, PS2 armsx2_upscale: the GS's
/// upscale multiplier), two steps more while Immersive runs (vr/stereo/immersive_resolution.h).
inline constexpr const char* kInternalResolutionPs1 = "VR/internal_resolution_ps1";
inline constexpr int kInternalResolutionPs1Default = 4;
inline constexpr int kInternalResolutionPs1Max = 16;
inline constexpr const char* kInternalResolutionPs2 = "VR/internal_resolution_ps2";
inline constexpr int kInternalResolutionPs2Default = 2;
inline constexpr int kInternalResolutionPs2Max = 8;
inline constexpr const char* kInternalResolutionPsp = "VR/internal_resolution_psp";
inline constexpr int kInternalResolutionPspDefault = 3;
inline constexpr int kInternalResolutionPspMax = 10;
/// Texture Filter, per console and per game: each core's own filters (vr/stereo/texture_filter.h
/// has the choices and the core options they set). 0 is the core's default.
inline constexpr const char* kTextureFilterPs1 = "VR/texture_filter_ps1";
inline constexpr const char* kTextureFilterPs2 = "VR/texture_filter_ps2";
inline constexpr const char* kTextureFilterPsp = "VR/texture_filter_psp";
inline constexpr int kTextureFilterDefault = 0;
/// Convergence, -100..100 (each eye's picture moves up to 1.5% of its width).
inline constexpr const char* kConvergence = "VR/convergence";
inline constexpr int kConvergenceDefault = 0;
/// Eye-Tracked Convergence and Eye Convergence Speed, 5..100 (Azahar's vr_eye_tracked_convergence,
/// vr_eye_convergence_speed; vr/stereo/eye_convergence.h).
inline constexpr const char* kEyeTrackedConvergence = "VR/eye_tracked_convergence";
inline constexpr bool kEyeTrackedConvergenceDefault = false;
inline constexpr const char* kEyeConvergenceSpeed = "VR/eye_convergence_speed";
inline constexpr int kEyeConvergenceSpeedDefault = 25;
/// HUD Depth, -50 (out) .. +50 (deeper).
inline constexpr const char* kHudDepth = "VR/hud_depth";
inline constexpr int kHudDepthDefault = 0;
/// Dominant Eye: Both Eyes, Left, Right.
inline constexpr const char* kDominantEye = "VR/dominant_eye";
inline constexpr int kDominantBoth = 0;
inline constexpr int kDominantLeft = 1;
inline constexpr int kDominantRight = 2;
inline constexpr int kDominantEyeDefault = kDominantBoth;
/// 3D Field of View, 100..160 (the 3D world's x and y divided by it / 100).
inline constexpr const char* kThreeDFov = "VR/3d_fov";
inline constexpr int kThreeDFovDefault = 100;
/// Window Parallax (Z-Buffer 3D): the head's sideways move moves both eyes' shift.
inline constexpr const char* kWindowParallax = "VR/window_parallax";
inline constexpr bool kWindowParallaxDefault = false;

// PSXR shell: the game folders the Games tab lists (PCSX2's own GameList keys, so its INI
// backend keeps them). One folder a line. Paths: the folder's own files; RecursivePaths: all
// below it too.
inline constexpr const char* kGameFolders = "GameList/Paths";
inline constexpr const char* kGameFoldersRecursive = "GameList/RecursivePaths";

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
/// Dominant Eye: host3d's kDominantEye above, one key for both (the Diorama's 3D Style Stereo
/// Screen reads it as Common::LayerDepth::DominantEye: the same 0 Both, 1 Left, 2 Right).
/// Edge Fill (Stereo Screen), Azahar's values: 0 Stretch, 1 Crop, 3 Black. 2, Overscan, isn't
/// offered: it shows what Azahar's GBA, Game Boy and DS cores have past the screen's edge (their
/// tile maps go on there), and PSXR's cores hand over the shown picture split by depth, cut at its
/// edge. A stored 2 reads as Black, which is what Azahar shows where a layer has nothing there.
inline constexpr const char* kEdgeFill = "VR/edge_fill";
inline constexpr int kEdgeFillStretch = 0;
inline constexpr int kEdgeFillCrop = 1;
inline constexpr int kEdgeFillBlack = 3;
inline constexpr int kEdgeFillDefault = kEdgeFillBlack;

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
/// Shader in the Diorama: the Shader is drawn on each layer (Azahar's gba_/ds_diorama_shader).
inline constexpr const char* kDioramaShader = "VR/diorama_shader";
inline constexpr bool kDioramaShaderDefault = true;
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

// PSXR achievements: RetroAchievements (vr/achievements), every console. PCSX2's own keys, so its
// PCSX2.ini has them where it always had. Global.
inline constexpr const char* kAchievements = "Achievements/Enabled";
inline constexpr bool kAchievementsDefault = false; ///< on with the sign-in
inline constexpr const char* kAchievementsHardcore = "Achievements/ChallengeMode"; ///< off
inline constexpr const char* kAchievementPopUps = "Achievements/Notifications";
inline constexpr bool kAchievementPopUpsDefault = true;
inline constexpr const char* kAchievementSound = "Achievements/UnlockSound";
inline constexpr bool kAchievementSoundDefault = true;
// The Qt page's only; from the next game. All off.
inline constexpr const char* kAchievementsEncore = "Achievements/EncoreMode";
inline constexpr const char* kAchievementsSpectator = "Achievements/SpectatorMode";
inline constexpr const char* kAchievementsUnofficial = "Achievements/UnofficialTestMode";

// PSXR desktop: pcsx2-qt's window only (the VR page's top rows; not on the VR menu, whose Switch
// to Flat bar sets kFlat). Global.
/// Flat: the game in the window, no headset (false: VR when a headset is there).
inline constexpr const char* kFlat = "VR/flat";
inline constexpr bool kFlatDefault = false;
/// Flat 3D: both eyes' pictures side by side in the window, from PSXR's own 3D.
inline constexpr const char* kFlat3D = "VR/flat_3d";
inline constexpr int kFlat3DOff = 0;
inline constexpr int kFlat3DSideBySide = 1;     ///< each eye at full width (the window twice as wide)
inline constexpr int kFlat3DHalfSideBySide = 2; ///< each eye squeezed into half the width
inline constexpr int kFlat3DDefault = kFlat3DOff;
/// Swap Eyes (Flat 3D): the left eye's picture on the right.
inline constexpr const char* kFlatSwapEyes = "VR/flat_swap_eyes";
inline constexpr bool kFlatSwapEyesDefault = false;

// PSXR display: Azahar VR's display, stats and controller settings (common/settings.h vr_*; the
// rows are the menu lane's, the values these). Stored as Azahar stores them.
/// Refresh Rate (Azahar's vr_refresh_rate, RC3): 0 Off (the system's rate), 1 Auto (follows the
/// game's FPS: 120 Hz for 60 FPS, 90 or 120 for 30; vr/refresh_rate.h AutoSelector), else Hz
/// (72 / 90 / 120 / 144: the highest offered up to it). Per game. Shown only where the runtime
/// offers two rates or more; SteamVR on the Frame offers its per-app one only (the launcher sets
/// it). Azahar's default is Off on the Frame and 90 on the Quest; PSXR's is 120 on the Frame and
/// PC VR (owner, Frame test 1) and Azahar's 90 on the standalone headsets (Quest, XR Elite).
inline constexpr const char* kRefreshRate = "VR/refresh_rate";
#if defined(__ANDROID__)
inline constexpr int kRefreshRateDefault = 90;
#else
inline constexpr int kRefreshRateDefault = 120;
#endif
/// Dynamic Resolution (Azahar's vr_dynamic_resolution): the internal resolution goes down a step
/// while the GPU misses frames and back up when it holds them, never under the Internal
/// Resolution setting (vr/dynamic_resolution.h). Global, as Azahar's.
inline constexpr const char* kDynamicResolution = "VR/dynamic_resolution";
/// On where the headset runs the game itself (Steam Frame, Quest, XR Elite), off on a PC (owner).
inline bool DynamicResolutionDefault() {
    return Platform::Standalone();
}
/// Show Stats (Azahar's vr_show_stats): the stats panel while a game runs. Global.
inline constexpr const char* kShowStats = "VR/show_stats";
inline constexpr bool kShowStatsDefault = false;
/// Stats Position (Azahar's vr_stats_position): 0 In Front, 1 On Wrist (the left controller).
inline constexpr const char* kStatsPosition = "VR/stats_position";
inline constexpr int kStatsInFront = 0;
inline constexpr int kStatsOnWrist = 1;
inline constexpr int kStatsPositionDefault = kStatsInFront;
/// Wrist Side (Azahar's vr_wrist_side), for every wrist display: 0 Back (like a watch), 1 Inside
/// (the palm side). Global.
inline constexpr const char* kWristSide = "VR/wrist_side";
inline constexpr int kWristSideDefault = 0;
/// Show Controllers (Azahar's vr_show_controllers). Per game.
inline constexpr const char* kShowControllers = "VR/show_controllers";
inline constexpr bool kShowControllersDefault = true;
/// Controllers in Front of Screen (Azahar's vr_controllers_in_front: 0 Off, 1 Primary, 2 Secondary,
/// 3 Both). PSXR has one screen: anything but 0 is on. Per game.
inline constexpr const char* kControllersInFront = "VR/controllers_in_front";
inline constexpr int kControllersInFrontDefault = 3;
/// Window Scale in percent, 100..200 (Azahar's vr_window_scale): PSXR's Qt window as shown in
/// the headset. Global.
inline constexpr const char* kWindowScale = "VR/window_scale";
inline constexpr int kWindowScaleDefault = 150;

} // namespace PSXR::VR::Keys
