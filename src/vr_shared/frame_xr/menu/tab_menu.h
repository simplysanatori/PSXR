// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// AzaharFrame tabmenu: the in-game menu as one panel in the structure of CitraVR's VR menu (a
// column of tabs on the left: Main, Position, Controls, Mods, Homebrew, Stats, Settings), drawn in Material 3
// (md3.h). This file is the menu's content, layout, drawing and hit testing; it knows nothing of
// OpenXR, Qt or the settings. The host fills a MenuModel with the current values, keeps a
// MenuView (the tab, what the beam points at, scrolling, an open menu), draws with Draw and maps
// the beam's point with HitTest; what a click does is the host's (frame_xr/menu_panel.cpp).
//
// The panel is kPanelW x kPanelH dp with kPanelRadius corners.

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "frame_xr/menu/core_rows.h"
#include "frame_xr/menu/edit_devices.h"
#include "frame_xr/menu/games_tab.h" // AzaharVR: the Games tab
#include "frame_xr/menu/homebrew_tab.h" // AzaharFrame emerald
#include "frame_xr/menu/list_scroll.h"  // AzaharFrame scroll
#include "frame_xr/menu/mods_tab.h" // AzaharFrame cheatstab
#include "frame_xr/menu/md3.h"
#include "frame_xr/menu/remap.h"

namespace FrameXr::Menu {

constexpr float kPanelW = 840.0f;
constexpr float kPanelH = 560.0f;
constexpr float kPanelRadius = 32.0f;
constexpr float kRowH = 72.0f; ///< a settings row; the lists scroll in steps of one
constexpr float kAutosaveCardH = 72.0f;  ///< AzaharFrame autosave: Load State's card
constexpr float kAutosaveItemH = 56.0f;  ///< and a row of its list

// AzaharFrame cheatstab: Mods; ui3: Homebrew (was a segment of Mods)
// AzaharVR: Games last here (saved nowhere, but others count on the numbers); second on the rail
enum class Tab : int { Main, Position, Stats, Controls, Mods, Homebrew, Settings, Games, Host, Count };

/// Everything on the menu a beam can point at.
enum class Id : int {
    None,
    TabButton, ///< index: the Tab
    // Main
    Continue,
    QuickSave,
    QuickLoad,
    SaveState,
    LoadState,
    Screenshot,
    Restart,
    AzaharWindow,
    SwitchToFlat,
    CloseGame,
    SlotsBack, ///< the slot list's back arrow
    Slot,      ///< index: the slot (1 to 10)
    // AzaharFrame autosave: Load State's Autosave card (owner's Option B)
    AutosaveCard,     ///< Keep 1: loads it; more: opens the list of them
    AutosaveEntry,    ///< index: MenuModel::autosaves (the card's list)
    AutosaveSettings, ///< "Autosave: Off"'s Settings: the Saves rows
    UndoLoad,         ///< the snackbar's Undo Load, after an autosave was loaded
    // Position
    ResetPosition,
    SwapScreens,
    HideBottomScreen,
    GazeDimSecondary, ///< Gaze-aware secondary screen / PokeDaisy dimming (switch)
    GazeDimAmount,    ///< how much it dims, 10 to 90 % (slider, under it while on)
    ScreenLayout, ///< AzaharFrame layout
    PrimaryScreenSize,
    SecondaryScreenSize,
    FreeScreenPosition,
    MoveScreens,  ///< AzaharFrame menu
    ScreenShape,
    ScreenCurve,
    ImmersiveOffset,
    ImmersiveOffsetReset,
    // Stats
    ShowStats,
    StatsPosition, ///< AzaharFrame statspos
    // Controls
    ControlsPage,
    TouchpadTouch,       ///< AzaharFrame menu: the Touchpad row (Tap for Input, Click for Input)
    EditControls,        ///< AzaharFrame menu
    RemapChip,           ///< AzaharFrame remap, index: the 3DS button (DsButton) of a chip
    RemapCancel,         ///< AzaharFrame remap: stop listening
    RemapReset,          ///< AzaharFrame remap: Reset to Default
    RemapDone,           ///< AzaharFrame remap: Done
    EditDevice,          ///< AzaharFrame padsui, index: the device in MenuModel::devices
    MouseMode,           ///< AzaharFrame padsui, index: 0 Bottom Screen, 1 Pointer
    RecentreAtEdge,      ///< AzaharFrame padsui: the selected device's Recentre at Edge
    UseDevice,           ///< AzaharFrame padsui: the selected device's Use This Device
    CursorSpeed,         ///< AzaharFrame padsui: the mouse's Cursor Speed (a slider, 0 to 4)
    BottomScreenReticle, ///< AzaharFrame mouse, index: 0 Off, 1 Left, 2 Right, 3 Headset
    ReticleAtEdge,       ///< AzaharFrame mouse, index: 0 Follow, 1 Snap to Middle
    ReticleSpeed,        ///< AzaharFrame reticle: a slider, 5 to 40 (tenths of 1x)
    ReticleCenter,       ///< AzaharFrame fixes7: Aim Only While Pressed (a switch)
    ReticleStick,        ///< AzaharFrame fixes7: Right Stick Moves Touch (a switch)
    ReticleEdgeCStick,   ///< AzaharFrame kiu: C-Stick at Edge (a switch)
    // Settings
    /// AzaharFrame reticle: the scope toggle on the Settings, Controls and Position tabs, index:
    /// 0 Global, 1 Per-Game (DrawScope); pointing at Per-Game while picked shows the count.
    Scope,
    /// AzaharFrame reticle: the scope's ⋮ menu button (no index); its menu's item 0 is Use
    /// Global Values for All.
    ScopeMore,
    SettingsSection, ///< AzaharFrame autosave: General, Graphics, Immersive (index)
    /// AzaharFrame useglobal: Use Global Value for one row (index: the row's Id). AzaharFrame
    /// reticle: no longer drawn (the chips went); Use Global Values for All uses it per row.
    UseGlobal,
    SavesHeader,   ///< AzaharFrame autosave: the "Saves" subheader (no action)
    Autosave,      ///< AzaharFrame autosave: autosave_enabled, per game
    AutosaveEvery, ///< a slider of kAutosaveEvery's stops (index 0 to 4), per game
    AutosaveKeep,  ///< a slider, 1 to 10, per game
    Background, ///< index of BackgroundOptions (vr_background: Black, Passthrough, Chroma Key)
    MenuPausesGame, ///< AzaharVR: a switch (vr_menu_pauses_game, global)
    /// AzaharVR passthrough: Key Color (vr_chroma_key_color, global), only while the Background
    /// is Chroma Key
    KeyColor,
    FaceButtons,
    PcFaceButtons, ///< AzaharVR: Face Buttons for Quest, XR Elite and Index controllers (per game)
    MotionControls,
    GyroAim,         ///< AzaharFrame kiugyro: Aiming, index: 0 Off, 1 Direct Aim, 2 Gyro Aim
    GyroSensitivity, ///< AzaharFrame kiugyro: a slider, 2 to 40 (tenths of 1x)
    TurnZone,        ///< AzaharFrame kiugyro: a slider, 0 to 30 (percent), Direct Aim only
    TurnSpeed,       ///< AzaharFrame kiugyro: a slider, 2 to 40 (tenths of 1x), Direct Aim only
                     ///< (AzaharFrame fixa: Horizontal Turn Speed)
    /// AzaharFrame fixa: Vertical Turn Speed, a slider, 2 to 40 (tenths of 1x), Direct Aim only
    TurnSpeedVertical,
    Recoil,          ///< AzaharFrame kiugyro: a switch, while Aiming is not Off
    WeaponInHand,    ///< AzaharFrame kiuguns: a switch, while Aiming is not Off
    LaserSight,      ///< AzaharFrame kiuguns: a switch, with Direct Aim
    MuzzleFlash,     ///< AzaharFrame kiuflash: a switch, with Weapon in Hand on
    Projectiles,     ///< AzaharFrame kiuflash: a switch, with Weapon in Hand on
    ProjectileSize,  ///< a slider, 50 to 200 (percent), with Projectiles on
    ProjectileSpeed, ///< a slider, 50 to 200 (percent), with Projectiles on
    ShowControllers,
    /// AzaharVR pchelp: Controllers, a menu button (index: vr_controller_type, 0 Automatic to 4
    /// Vive XR Elite / Focus 3), global, PC builds only (MenuModel::controller_type_row)
    ControllerType,
    ControllersInFront, ///< AzaharFrame ctrlfront: Controllers in Front of Screen, index: 0 Off,
                        ///< 1 Primary, 2 Secondary, 3 Both (vr_controllers_in_front), global
    WindowScale,
    Depth3d,            ///< AzaharFrame depth3d: Settings::values.factor_3d, per game
    InternalResolution, ///< AzaharFrame menuux: resolution_factor, per game (a menu, 1x to 8x)
    DynamicResolution,  ///< AzaharFrame menuux: vr_dynamic_resolution, global
    TextureFilter,      ///< AzaharFrame menuux: texture_filter, per game
    AsyncShaders,       ///< AzaharFrame menuux: async_shader_compilation, per game
    AccurateImageCopies, ///< AzaharFrame accxfer, xfergpu: image_copy_accuracy, per game
    FastForwardSpeed,   ///< AzaharFrame menuux: turbo_limit, global
    FastForwardAudio,   ///< AzaharFrame ffaudio: fast_forward_audio, per game (Sped Up, Normal Pitch, Muted)
    ImmersiveMode,
    /// AzaharFrame fovaxis: "Render Margin: Horizontal" and "Render Margin: Vertical" (were one
    /// Render Margin row, WiderView): Off, 1.1x to 1.4x, per game (frame_xr/render_margin.h)
    MarginX,
    MarginY,
    GameFov,
    MatchCamera, ///< AzaharFrame depth: Detect Game FOV, per game
    ScaleX, ///< AzaharFrame kiu: Horizontal Scale, a slider of -100 to +100 % (5 % steps), per game
    ScaleY, ///< AzaharFrame kiu: Vertical Scale, as ScaleX
    /// AzaharFrame fovscale: how the scales act, Stretch | Field of View
    /// (vr_immersive_scale_mode), per game
    ScaleMode,
    /// AzaharFrame fovaxis: Fill View, a button under Scale Mode: the size and both scales once
    /// so the screen covers the view (Immersive::FillView)
    FillView,
    WorldScale, ///< AzaharFrame natural: World Scale (vr_immersive_world_scale), per game
    FollowScreen, ///< AzaharFrame natural: Follow Screen Size (vr_immersive_follow_screen), per game
    SeeThroughSky, ///< AzaharVR passthrough: See-Through Sky (vr_see_through_sky), per game
    UseAllCpuCores, ///< AzaharVR cpuwide: a switch (vr_use_all_cpu_cores, global), Frame only
    /// AzaharFrame flash; fixa: the Immersive section's Motion Clarity, the Full modes
    /// (vr_motion_clarity_immersive), per game, never locked
    MotionClarity,
    /// AzaharFrame fixa: the Graphics section's Motion Clarity, the Off and Wide modes
    /// (vr_motion_clarity_normal), per game, never locked
    MotionClarityNormal,
    /// AzaharFrame fixa: Match Bottom Screen Brightness (vr_motion_clarity_match_bottom), the row
    /// under each Motion Clarity row while that row is on: MatchBottom under the Immersive
    /// section's, MatchBottomNormal under the Graphics section's; one key, per game, never locked
    MatchBottom,
    MatchBottomNormal,
    /// AzaharFrame projdef: Primary Screen as Panel, a switch, first under Experimental
    /// (the opposite of vr_screens_in_projection), per game, never locked
    ScreenAsPanel,
    /// AzaharVR foveation: Foveated Rendering (vr_foveated_rendering), 0 Off, 1 Low, 2 Medium,
    /// 3 High, per game, under Experimental (eye-tracked headsets only), with its four ring rows
    /// under it
    FoveatedRendering,
    FoveationInnerRadius,
    FoveationMiddleRadius,
    FoveationMiddleRate,
    FoveationOuterRate,
    /// AzaharVR: Refresh Rate (vr_refresh_rate), per game, standalone headsets that offer two or more
    /// of 72, 90 and 120 Hz: an index of RefreshRateOptions
    RefreshRate,
    MoreSettings,
    HelpHeader,    ///< AzaharFrame crashreport: General's "Help" subheader (no action)
    ReportProblem, ///< AzaharFrame crashreport: Report a Problem (a dialog in Azahar's window)
    AboutApp,      ///< AzaharFrame crashreport: About Azahar for Frame (the same)
    // Mods (AzaharFrame cheatstab): mods_tab.h
    ModsSegment,    ///< index: ModsSegment
    DownloadCheats, ///< the Cheats segment's
    CheatsWindow,   ///< Azahar's cheat editor
    Cheat,          ///< index: MenuModel::mods.cheats.cheats (Cheats::Online::SetCheatEnabled's)
    // The Mods tab's Mods and Textures segments (AzaharFrame texui): mods_segments.h
    InstallMods,   ///< opens Install Mods
    ModsBack,      ///< Install Mods' back button
    Mod,           ///< index: mods.mods.loaded (the row: a managed mod on or off)
    ModRemove,     ///< index: mods.mods.loaded
    ModInstall,    ///< index: mods.mods.available
    DialogConfirm, ///< the dialog's Replace / Remove
    DialogCancel,  ///< and its Cancel / OK
    CustomTextures,
    TexturePack, ///< index: mods.textures.packs (its checkbox; AzaharFrame texlayers)
    TexturePreload,
    RestartGame, ///< the snackbar's Restart
    ModNote,     ///< AzaharFrame modcat2: an Install Mods row's name (tooltip: the entry's notes);
                 ///< index: mods.mods.available
    PackNote,    ///< AzaharFrame modcat2: a Download Packs row's name (tooltip: the notes); index:
                 ///< mods.textures.downloads
    ModVersion,  ///< AzaharFrame modcat: a mod's version chip (the tooltip's anchor); index:
                 ///< mods.mods.available
    ModLink,     ///< "Created by <author>": index into the page's list (loaded or available)
    DownloadPacks, ///< the Textures segment: opens Download Packs
    TexturesBack,  ///< Download Packs' back button
    PackDownload,  ///< index: mods.textures.downloads (Download / Try Again)
    PackCancel,    ///< index: mods.textures.downloads
    PackLink,      ///< index: mods.textures.downloads ("Created by <author>")
    PackDelete,    ///< index: mods.textures.packs (one with can_delete)
    // AzaharFrame zipinstall: Install from Zip (mods_segments.h ZipModel)
    InstallFromZip, ///< index: ZipTarget (on Download Packs and Install Mods)
    ZipBack,        ///< the page's back button
    ZipChip,        ///< index: mods.zip.chips
    ZipUp,          ///< the ".." row
    ZipEntry,       ///< index: mods.zip.entries
    ZipChoice,      ///< index: mods.zip.choices
    // The Homebrew tab (AzaharFrame emerald; ui3: its own tab): homebrew_tab.h, index:
    // homebrew.items
    HomebrewInstall,
    HomebrewUpdate,
    HomebrewPlay,
    // AzaharFrame ui2: the Cheats segment's own cheats (cheat_entry.h)
    AddCheat,         ///< a name and a code on the game's keyboard
    InstallCheatFile, ///< Install from Zip's browser, for a cheat file (.txt or a zip of one)
    ModCancel,        ///< AzaharFrame integ3: Cancel while a catalog mod downloads; index:
                      ///< mods.mods.available
    // AzaharFrame compat: entries for another version (mods_segments.h ModOffer::mismatch)
    ModCompat,  ///< a mod's "Not for Your Version" and region chips (the tooltip's anchor); index:
                ///< mods.mods.available
    PackCompat, ///< the same on Download Packs; index: mods.textures.downloads
    TurnBackOn, ///< the "Turned Off" snackbar's action
    // AzaharFrame texparts: a pack's Customize page (mods_segments.h TexturePartsModel)
    PackCustomize, ///< index: mods.textures.packs
    PartsBack,     ///< the page's back button
    PartsAllOn,
    PartsAllOff,
    TexturePart,       ///< index: mods.textures.parts.rows (a checkbox or a radio button)
    PartUp,            ///< index: mods.textures.parts.rows
    PartDown,          ///< index: mods.textures.parts.rows
    // AzaharFrame texlayers: Enabled Textures (mods_segments.h TexturesModel::layers)
    TextureLayer, ///< index: mods.textures.layers (its checkbox)
    LayerUp,      ///< index: mods.textures.layers
    LayerDown,    ///< index: mods.textures.layers
    HomebrewReinstall, ///< AzaharFrame ui3: installed and no newer release seen; index:
                       ///< homebrew.items
    HomebrewCheck,     ///< AzaharFrame ui3: Check for Updates; index: homebrew.items
    // AzaharFrame emhb: Uninstall and its dialog (homebrew_tab.h HomebrewDialog)
    HomebrewUninstall,     ///< index: homebrew.items
    HomebrewDialogCheck,   ///< Also Delete Save Data
    HomebrewDialogConfirm, ///< Uninstall (or OK)
    HomebrewDialogCancel,
    // AzaharFrame ui3: Optimize for Frame on a pack's page (mods_segments.h PackOptimize)
    OptimizePack,   ///< Optimize for Frame (the estimate, then the dialog)
    OptimizeStop,   ///< Stop while it converts
    UseOriginal,    ///< back to the PNG pack (from the next start)
    OptimizeNudge,  ///< the "Optimize <Pack> for Frame?" snackbar's Optimize: the pack's page
    UpdateNote,     ///< the "Update Available: <Pack>" snackbar's Update: opens Download Packs
    RemoveOriginal, ///< AzaharFrame ui3: the optimized pack's original, deleted after a dialog
    DialogExtra,    ///< AzaharFrame memwarn: a notice's third button (ModsDialog::extra), first
    Scrollbar,      ///< AzaharFrame scroll: a long list's scrollbar (MenuLayout::bar)
    CheatsOtherVersion, ///< AzaharFrame scroll: the Cheats list's "For Another Version" section
    CheatGroup,         ///< Collapsible category/folder header in the Cheats list (index = group)
    // AzaharFrame ctgp7: the Mods tab's CTGP-7 segment (ctgp7_tab.h)
    Ctgp7Install,
    Ctgp7Launch,
    Ctgp7Cancel,
    Ctgp7Website, ///< Official Website ("Open ctgp-7.github.io?" first)
    Ctgp7Uninstall, ///< "Uninstall CTGP-7?" (the Qt side asks)
    DialogCheck,    ///< a dialog's checkbox (ModsDialog::check; MenuView::dialog_check)
    // AzaharFrame kiufix: Aiming's new rows (the Controls tab, with Aiming moved from General)
    RecoilCharged,     ///< a slider, 0 to 100 (percent), while Recoil is on
    RecoilRapid,       ///< a slider, 0 to 100 (percent), while Recoil is on
    WeaponSize,        ///< index: 0 Game Size, 1 Hand Size, while Weapon in Hand is on
    WeaponScale,       ///< a slider, 50 to 150 (percent), while Weapon in Hand is on
    CalibrateAim,      ///< Direct Aim's Check Aim (kiuaim2; was Calibrate Aim): closes the menu, starts it
    CalibrateAimReset, ///< its Reset (the game's Check Aim map goes)
    AimingDivider,     ///< the Controls tab's divider above Aiming (no action)
    // AzaharFrame kiufix: the Mods tab's Angel's Aim segment (angels_aim_tab.h)
    AngelsAimLink,     ///< AzaharFrame kiuaim: Settings, Immersive: opens the Angel's Aim page
    AngelsAimReport,   ///< Report an Issue ("Open GitHub?" first)
    AngelsAimSend,     ///< AzaharFrame kiumenus: Send Report (Azahar's window, its own dialog)
    // AzaharFrame kiuaim3: Direct Aim's rows (the Controls tab, with Direct Aim)
    KeepOnScreen, ///< Keep Reticle on Screen: a switch (vr_light_gun_lock)
    GripFreesAim, ///< index: 0 Hold, 1 Toggle (vr_light_gun_grip)
    TurnZoneFrom, ///< index: 0 Screen Edge, 1 Aim Box (vr_light_gun_turn_zone_from)
    // AzaharFrame kiuopacity
    WeaponOpacity,     ///< a slider, 20 to 100 (percent), while Weapon in Hand is on
    ProjectileOpacity, ///< a slider, 20 to 100 (percent), with Projectiles on
    // AzaharFrame kiuweap2
    MuzzleFlashSize, ///< a slider, 50 to 300 (percent), with Muzzle Flash on
    // AzaharFrame hudmove: HUD Spacing, sliders of 0 to 150 % (vr_immersive_hud_spacing_x,
    // _up_down), per game, under Experimental, never locked
    HudSpacingX,
    HudSpacingY,
    // AzaharFrame kiufire
    TriggerLayout, ///< index: 0 Original, 1 Fire and Power (vr_kiu_trigger_layout), Kid Icarus only
    // AzaharFrame kiutoggles: Angel's Aim's first-person options, per game, on the Angel's Aim page,
    // shown only while Kid Icarus: Uprising is open and Immersive Mode is Angel's Aim
    // (AngelsAimRowsShown)
    // AzaharFrame kiu131: Bottom Screen replaces Secondary Screen on Wrist and Talk Panel
    KiuBottomScreen, ///< index: Bottom Screen's Off, Persistent, Wrist (vr_kiu_bottom_screen)
    /// AzaharVR: Screen Layout: Wrist, its Secondary Screen's size, opacity and place (the
    /// Position tab)
    WristScreenSize,
    WristScreenOpacity,
    WristScreenAngle,
    WristScreenAlong,
    KiuBottomSize,   ///< a slider, 50 to 200 (percent), with Bottom Screen not Off
    KiuOverShoulder, ///< index: Camera's First Person, Third Person, Game's Camera
                     ///< (vr_kiu_over_shoulder, vr_kiu_game_camera; AzaharFrame kiu133: was a switch)
    KiuSnapTurn,     ///< index: Turning's Smooth, 30, 45, 60, 90 degrees (vr_kiu_snap_turn)
    KiuBottomOpacity, ///< AzaharFrame kiu131: a slider, 20 to 100 (percent), with it not Off
    KiuBottomReset,   ///< a button: Persistent back to its place (vr_kiu_bottom_x, _y)
    WristSide,        ///< index: 0 Back, 1 Inside (vr_wrist_side), global, the Stats tab
    KiuReticleSize,   ///< a slider, 30 to 150 (percent): the game's reticle in first person
    KiuMarkerSize,    ///< AzaharVR: a slider, 20 to 100 (percent), 15 Off: the markers over enemies
    KiuPitOpacity,    ///< AzaharFrame kiu133: a slider, 20 to 100 (percent), with Camera not First Person
    KiuWristAngle, ///< AzaharFrame kiu140: a slider, 0 to 360 degrees, with Wrist (vr_kiu_wrist_angle)
    KiuWristAlong, ///< AzaharFrame kiu140: a slider, -12 to 25 cm, with Wrist (vr_kiu_wrist_along)
    KiuCutscenes, ///< AzaharFrame kiu140: index: Cutscenes' In View, Primary Screen (vr_kiu_cutscenes)
    KiuHud, ///< AzaharFrame kiu140: index: HUD's Game's Own, In View (vr_kiu_hud)
    KiuHudSize, ///< AzaharFrame kiu140: a slider, 40 to 200 percent (vr_kiu_hud_size)
    KiuHudOpacity, ///< AzaharFrame kiuhs3a: a slider, 20 to 100 percent (vr_kiu_hud_opacity)
    KiuArm, ///< AzaharFrame kiu140: index: Off, On (vr_kiu_arm)
    KiuHudLinked, ///< AzaharFrame kiu140: index: Separate, Linked (vr_kiu_hud_linked)
    KiuHudAcross, ///< AzaharFrame kiu140: a slider, -40 to 40 degrees (vr_kiu_hud_across)
    KiuHudHeight, ///< AzaharFrame kiu140: a slider, -40 to 40 degrees (vr_kiu_hud_height)
    KiuBarAcross, ///< AzaharFrame kiu140: a slider, -40 to 40 degrees (vr_kiu_bar_across)
    KiuBarHeight, ///< AzaharFrame kiu140: a slider, -40 to 40 degrees (vr_kiu_bar_height)
    KiuScoreAcross, ///< AzaharFrame kiu140: a slider, -40 to 40 degrees (vr_kiu_score_across)
    KiuScoreHeight, ///< AzaharFrame kiu140: a slider, -40 to 40 degrees (vr_kiu_score_height)
    KiuSubtitleHeight, ///< AzaharFrame kiu140: a slider, -40 to 40 degrees (vr_kiu_subtitle_height)
    KiuSubtitleSize, ///< AzaharFrame kiu140: a slider, 50 to 250 percent (vr_kiu_subtitle_size)
    KiuTalkPortraits, ///< AzaharFrame kiuaim: index: Hidden, Shown (vr_kiu_talk_portraits)
    KiuTalkPortraitsOpacity, ///< AzaharFrame kiuaim: a slider, 20 to 100 percent, while Shown
    KiuPortraitsLinked, ///< index: Separate, Linked, while Shown (vr_kiu_portraits_linked)
    KiuPortraitsAcross, ///< a slider, -40 to 40 degrees, while Separate (vr_kiu_portraits_across)
    KiuPortraitsHeight, ///< a slider, -40 to 40 degrees, while Separate (vr_kiu_portraits_height)
    KiuStickClick, ///< AzaharFrame kiucam: index: Switch Camera, Swap Screens (vr_kiu_stick_click)
    Kiu60Fps, ///< AzaharFrame kiu60: index: Off, On (vr_kiu_60fps)
    Pd3dsCamera, ///< Optional PokeDaisy 3DS mod: index: Off, On (vr_pd3ds_camera)
    Pd3dsZoom,   ///< Optional PokeDaisy 3DS mod: index: 1x, 1.35x, 1.75x (vr_pd3ds_zoom)
    Pd3dsCompanion,         ///< PokeDaisy 3DS: Off, On (vr_pd3ds_companion)
    Pd3dsCompanionLocation, ///< PokeDaisy 3DS / DS: Secondary Screen, Side Panel
    PdCompanionFlat,        ///< PokeDaisy DS: Off, On (pd_companion_flat)
    PokeHudUpscaling, ///< PokeDaisy (GBA/GB): MMPX, xBRZ, Same as Game, Off (vr_pokedaisy_hud_upscaling)
    KiuHideOffHand, ///< AzaharFrame kiuhands: index: Off, On (vr_kiu_hide_off_hand)
    KiuPowerMenu, ///< AzaharFrame kiuaim: index: Off, Off Hand, Health Bar, Middle, Score (vr_kiu_power_menu)
    KiuPowerMenuAcross, ///< a slider, -40 to 40 degrees, on the HUD (vr_kiu_power_menu_across)
    KiuPowerMenuHeight, ///< a slider, -40 to 40 degrees, on the HUD (vr_kiu_power_menu_height)
    KiuPowerMenuOpacity, ///< AzaharFrame kiuaim: a slider, 20 to 100 percent, while not Off
    /// AzaharFrame kiuhud2: Bottom Screen HUD's heading and its switches, while Bottom Screen is Off
    KiuBottomHudHeader,
    KiuBottomHudHearts, ///< a switch (vr_kiu_bottom_hud_hearts)
    KiuBottomHudItems,  ///< a switch (vr_kiu_bottom_hud_items)
    KiuBottomHudPopup,  ///< a switch (vr_kiu_bottom_hud_popup)
    /// AzaharFrame kiuaim: the Angel's Aim page's group rows, Back and More (angels_aim_tab.h)
    AngelsAimGroup,
    // Non-3DS core rows (GBA / GB / DS / DSi)
    CoreHeader,
    GbaSolarLevel,
    DsConsoleMode,
    DsTouchEnabled,
    DsMicBlow,
    DsLidToggle,
    DsScreenRotation,
    DsPrimaryScreen, ///< AzaharVR ds-follow3d: index: Top Screen, 3D Screen (ds_primary_screen)
    ImportSave,
    SecondScreen,     ///< GBA and Game Boy games: index of SecondScreenOptions (gba_second_screen)
    AllowGameEditing, ///< GBA and Game Boy games: a switch (gba_allow_editing)
    GbaDsHeader,
    PokeDaisyHeader,
    // Common::AltCore::DriverOption, in its order (OptionOf)
    RotatePages, ///< a switch (gba_rotate_pages)
    TurnPage,    ///< a button
    MapRefresh,  ///< index of kMapRefreshFrames (gba_map_refresh)
    AutoRun,     ///< and on: PokeDaisy's own, kept in its settings.txt
    RunIndoors,
    WildEncounters,
    ReusableTms,
    InstantText,
    TradeEvolutions,
    PokeHud,
    PokeDarkMode,
    BattleInfo,
    BattleHints,
    OneTapMoves,
    BattleStyle, ///< index: 0 Gen 4, 1 Gen 5
    QuickMenuStyle, ///< index: 0 Ring, 1 Grid
    ScreenGap,      ///< a slider, 0 to 20 degrees (vr_screen_gap), per game; the Position tab
    // The Games tab (games_tab.h)
    GameTile, ///< index: the game in MenuModel::games.list
    GameOptions, ///< a tile's three dots; index as GameTile's
    GameOption,  ///< an item of its menu; index: GameAction
    GameChip,    ///< index: Common::SystemFilter
    GamesSearch,      ///< the menu's keyboard
    GamesSearchChip,  ///< the same, with the text
    GamesSearchClear, ///< the chip's close glyph, and No Matches' button
    GamesSort,        ///< its menu; index: GamesSort
    GamesAddFolder,
    ControlsSection, ///< the Controls tab's section buttons: Buttons, Pointing, Motion
    ExperimentalHeader, ///< the Graphics and Immersive sections' "Experimental" subheader (no action)
    GamesHeader, ///< the Settings tab's Games rows, with a Games tab only
    DownloadGameCovers, ///< a switch: covers by themselves
    DownloadThumbnails, ///< for the games the Games tab shows
    LayerDepth,       ///< a slider, 0 to kMaxLevel (layer_depth)
    Ds3dDepth,        ///< DS games: a slider, 0 to 100 % (ds_3d_depth), shown while Layer Depth is on
    InvertDepth,      ///< a switch (invert_depth), shown while Layer Depth is on
    DepthEdges,       ///< index: Stretch, Crop, Overscan, Black (depth_edges), while Layer Depth is on
    DepthOn,          ///< DS games: index: both screens, top, bottom (ds_depth_on), as that one
    DepthFollows,     ///< index: the DS's screens, the slots (ds_depth_by_slot), as that one
    // Next-gen 3D (per-system under Settings -> Graphics -> Experimental; draft labels)
    StereoStyle,      ///< GB/GBA/DS 3D Style: 0 Stereo Screen, 1 Diorama
    DominantEye,      ///< GB/GBA/DS (Flat Stereo): 0 Balanced, 1 Left, 2 Right
    DioramaVolume,    ///< GB/GBA/DS (3D Diorama): 0 Flat, 1 Slices, 2 Bas-Relief, 3 Extruded
    DioramaShadows,   ///< GB/GBA/DS (3D Diorama): 0 Off, 1 Soft, 2 Strong
    DioramaAutoDepth, ///< GB/GBA/DS (Diorama) Auto Depth: 0 Off, 1 By Role (a saved 2, the old Y-Sort, is By Role)
    HudDepth,         ///< 3DS & DS: slider -50..+50
    Convergence,      ///< Convergence: slider -100..+100 (every system with 3D)
    EyeTrackedConvergence, ///< Eye-tracked auto-convergence for 3D / 3D Conversion (switch)
    HoloWindow,            ///< 3DS, Z-Buffer or Geometry 3D: the picture follows the head sideways (switch)
    EyeConvergenceSpeed,   ///< Eye-tracked auto-convergence smoothing speed (5..100% slider)
    StereoDebugTint,  ///< 3DS & DS: 0 Off, 1 Cyan / Red, 2 Depth Heat, 3 Layer ID
    Synthetic3d,      ///< 3DS 3D Conversion: 0 Off, 1 Z-Buffer 3D, 2 Geometry 3D
    Shader,           ///< Per-console curated shaders + Custom (.slang) (draft label)
    BrowseShader,     ///< Opens VR .slang / .slangp folder browser (draft label)
    ShaderStrength,   ///< 0..100% shader intensity slider (draft label)
    CrtCurvature,     ///< 0..100% CRT barrel curvature slider (draft label)
    ShaderSecondary,  ///< Switch: apply shader to secondary screen too (draft label)
    SuperResolution,  ///< Segmented: 0 Off, 1 AMD CAS, 2 SGSR 1, 3 SGSR 2
    SuperResolutionSharpness, ///< Slider: 0..100% sharpness
    MetaSuperResolution, ///< Segmented: 0 Off, 1 Normal, 2 Quality (Quest MQSR)
    FrameGen,            ///< Segmented: 0 Off, 1 2x, 2 3x, 3 60, 4 90, 5 120 (LSFG)
    FrameGenFlow,        ///< Slider: 25..100% LSFG optical-flow scale
    ImportLosslessDll,   ///< AzaharVR: a Link under Frame Generation while it is on: the file browser
                         ///< (ZipTarget::LosslessDll) copies the player's Lossless.dll
    OptimizePreset,      ///< Button: AzaharVR Optimize measures (optimize_probe.h)
    MenuSounds,          ///< Switch: subtle VR menu navigation sound cues (global)
    DioramaShader,    ///< Switch: apply shader inside Depth Layers (draft label)
    ColorCorrection,  ///< GB/GBA/DS LCD colour correction (draft label)
    GbPalette,        ///< GB/DMG live colour palette preset (draft label)
    GbaMapSplit,      ///< GBA Depth Layers gen-3 map BG split: Merged / Split All (draft label)
    CameraZoom,       ///< 3DS experimental 3D world zoom-out: 100..160% (draft label)
    CameraPullback,   ///< Immersive Full (6DoF) camera pullback: -100..+300 cm (draft label)
    /// AzaharVR: Position's Move Screens (PC schemes only): the menu goes, the grips grab the
    /// screens until B (docs/PCVR_PLAN.md 3.4)
    MoveScreensMode,
    /// Edit Controls: Share Buttons (global): a pressed button is added, nothing swaps (draft label)
    ShareButtons,
    /// A button of the host's own, first in the Console section (HostRules::console_button names
    /// it; there is none without it)
    HostConsoleButton,
    /// Whether the game is 2D or 3D, for a host whose cores can't always tell (index: Auto, 2D, 3D);
    /// its rules show it (HostShows)
    HostGameType,
    /// The Graphics section's pages (HostRules::behind): each opens the rows behind it (draft labels)
    More3dSettings,
    PictureSettings,
    PerformanceSettings,
    HostItem, ///< an item of the host's own tab (HostPage), index its number
    Count
};
constexpr int kIdCount = static_cast<int>(Id::Count);

/// A row's label (no action; the tooltip's anchor).
constexpr int kLabelIndex = -3;
/// An open menu's own area (no action, but nothing under it is hit).
constexpr int kMenuAreaIndex = -2;

/// What the beam points at: an item and, for segmented buttons, menus and slots, the option.
struct Target {
    Id id = Id::None;
    int index = -1;
    bool operator==(const Target&) const = default;
};

/// Why an item cannot change now (its tooltip says so).
enum class Lock : uint8_t {
    None,
    GameValue,   ///< the game has its own value, while Global is chosen
    FullOnly,    ///< only in the Full immersive modes (TabMenu finds these itself)
    Unavailable, ///< the runtime does not offer it
    AtLowest,    ///< AzaharFrame menuux: Dynamic Resolution at 1x Internal Resolution
    InPassthrough, ///< AzaharFrame vis: Show Controllers while the Background is Passthrough
    BackgroundBlack, ///< AzaharVR passthrough: See-Through Sky while the Background is Black
    AutosaveOff,   ///< AzaharFrame autosave: Every and Keep while Autosave is off
    EditingOff,    ///< AzaharVR: what edits the game while Allow Game Editing is off
    NoGameValues,  ///< AzaharFrame reticle: the scope's ⋮ while nothing on the tab is per game
    NoGame,        ///< AzaharFrame reticle: the scope with no game that can have its own values
    DioramaAt1x,   ///< Next-gen 3D: a DS game's 3D Diorama, drawn from its 1x picture only
    GbcEnhanced,   ///< GB Palette unavailable on GBC and GBC-enhanced games
};

struct SaveSlot {
    int slot = 0;
    std::string time; ///< "" = empty
    bool other = false; ///< AzaharFrame savestate: from another build ("From 1.1.1"): dimmed
    bool operator==(const SaveSlot&) const = default;
};

/// AzaharFrame autosave: Every's stops, in minutes (core/autosave.h kEveryMinutes).
constexpr std::array<int, 5> kAutosaveEvery{1, 2, 5, 10, 15};

/// AzaharFrame autosave: an autosave's top screen (straight RGBA, rows top down).
struct AutosavePicture {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};
/// AzaharFrame autosave: one autosave on Load State's card and its list, newest first.
struct AutosaveCard {
    std::string ago;   ///< "Just Now", "3 Minutes Ago", ... (core/autosave.h Ago)
    std::string time;  ///< "2026-11-12 10:14", or "From 1.1.1" when `other`
    std::string clock; ///< "10:14" (the list's right column), or "From 1.1.1"
    bool other = false; ///< made by another build: dimmed, still loads (after Load Anyway)
    std::shared_ptr<const AutosavePicture> picture; ///< null: an icon
    std::string id; ///< AzaharFrame advfix: Autosave::EntryId, sent back when it is tapped
    bool operator==(const AutosaveCard&) const = default;
};

/// The values the menu shows (the host's, read from the settings every frame).
/// AzaharFrame kiugyro: Aiming's choices are shown Off, Direct Aim, Gyro Aim, but stored as
/// vr_gyro_aim has always been (0 Off, 1 Gyro, 2 Light Gun), so older builds read the same value:
/// the two middle ones trade places between the stored value and the shown index.
constexpr int AimingIndexOf(int stored) {
    return stored == 1 ? 2 : (stored == 2 ? 1 : 0);
}
constexpr int AimingValueAt(int index) {
    return index == 1 ? 2 : (index == 2 ? 1 : 0);
}
/// AzaharFrame kiufire: Trigger Layout's choices are shown Fire and Power, Original, but stored
/// 1 and 0 (vr_kiu_trigger_layout: 0, the default, is Original), so the two trade places.
constexpr int TriggerLayoutIndexOf(int stored) {
    return stored == 1 ? 0 : 1;
}
constexpr int TriggerLayoutValueAt(int index) {
    return index == 0 ? 1 : 0;
}

/// AzaharFrame kiutoggles: Turning's choices in the shown order, in degrees (0 Smooth), as
/// vr_kiu_snap_turn stores them; a stored value not among them shows as Smooth (what it does).
inline constexpr std::array<int, 5> kSnapTurnDegrees{0, 30, 45, 60, 90};
constexpr int SnapTurnIndexOf(int degrees) {
    for (int i = 0; i < static_cast<int>(kSnapTurnDegrees.size()); i++) {
        if (kSnapTurnDegrees[static_cast<std::size_t>(i)] == degrees) {
            return i;
        }
    }
    return 0;
}
constexpr int SnapTurnDegreesAt(int index) {
    return index >= 0 && index < static_cast<int>(kSnapTurnDegrees.size())
               ? kSnapTurnDegrees[static_cast<std::size_t>(index)]
               : 0;
}
/// AzaharFrame kiutoggles: Angel's Aim's first-person rows show: Kid Icarus: Uprising is open
/// (`kiu_open`, MenuModel::mods.angels_aim.shown) and Immersive Mode is Angel's Aim (stored 4).
constexpr bool AngelsAimRowsShown(bool kiu_open, int immersive_mode) {
    return kiu_open && immersive_mode == 4;
}

/// AzaharFrame kiu140: HUD Spacing's rows: not while Angel's Aim's HUD is In View, which places the
/// HUD's pieces whole and leaves HUD Spacing out (immersive.cpp).
constexpr bool HudSpacingRowsShown(bool angels_aim, int kiu_hud) {
    return !angels_aim || kiu_hud == 0;
}

/// AzaharFrame kiuweap2: Aiming turned on: from Off (`stored_before`, vr_gyro_aim's 0) to Direct
/// Aim or Gyro Aim (`index_after`, the shown index 1 or 2), while Kid Icarus: Uprising is open
/// (`kiu_open`) and the prompt has not been shown (`shown`).
constexpr bool AngelsIntroDue(int stored_before, int index_after, bool kiu_open, bool shown) {
    return kiu_open && !shown && stored_before == 0 && (index_after == 1 || index_after == 2);
}

/// Another emulator's own controller on Edit Controls in place of the 3DS (MenuModel::edit_pad;
/// TabMenu::SetEditPad draws it): its chips by target, the numbers the host gives
/// MenuView::remap.listening and Target{Id::RemapChip, target} (not kDsCirclePad or kDsCStick,
/// which listen for a stick). None: the 3DS, as before.
struct EditPad {
    std::vector<int> left;  ///< the left column's chips, top to bottom
    std::vector<int> right; ///< the right column's
    std::vector<int> under; ///< the row under the drawing, left to right
    std::vector<std::string> text; ///< by target: what drives it now ("" None)
    bool Shown() const {
        return !left.empty() || !right.empty() || !under.empty();
    }
    bool operator==(const EditPad&) const = default;
};

struct MenuView;

/// A tab of the host's own (Tab::Host, while MenuModel::host_page is set): its name on the rail and
/// what it draws in the pane. What it shows never changes: the host makes a new one, and the menu
/// draws again.
struct HostPage {
    virtual ~HostPage() = default;
    std::string label;
    char32_t icon = 0; ///< md3_fonts.h Icon::
    /// An item of the page as the beam finds it: Target{Id::HostItem, item}, its tooltip Tip(item).
    using Hit = std::function<void(const Rect& r, int item)>;
    virtual void Draw(Kit& kit, const MenuView& view, const Rect& pane, const Hit& hit) const = 0;
    /// What scrolls, for a page taller than the pane: `list_h` tall in rows of `list_row_h`, from
    /// `list_top` under the pane's top (0: nothing). DrawList draws it `scroll` further up, cut to
    /// `list`; Draw draws what stays.
    float list_h = 0.0f, list_top = 0.0f, list_row_h = kRowH;
    virtual void DrawList(Kit&, const MenuView&, const Rect& /*list*/, float /*scroll*/,
                          const Hit&) const {}
    virtual std::string Tip(int item) const = 0; ///< "" none
};

struct MenuModel {
    std::string game_title;
    bool quick_load_available = true;
    std::vector<SaveSlot> save_slots; ///< slots 1 to 10
    ModsDialog notice; ///< AzaharFrame savestate: a dialog over the whole menu (ModsDialogKind::Notice)
    // Position
    bool hide_bottom_screen = false;
    int screen_shape = 0;  ///< Settings::values.vr_top_aspect
    int screen_layout = 0; ///< 0 Stacked, 1 Side by Side (AzaharFrame layout), 2 Wrist (AzaharVR)
    int screen_gap = 4;    ///< degrees (vr_screen_gap)
    bool second_free = false; ///< the Secondary Screen has a place of its own (Detach Screens)
    int primary_screen_size = 100;   ///< 50 to 1000 % (top_scale)
    int secondary_screen_size = 100; ///< 25 to 1000 % (linked vr_secondary_screen_scale or second_scale)
    bool free_screen_position = false; ///< move screen anywhere in 3D space (vr_free_screen_position)
    int move_screens = 0;  ///< 0 Off, 1 Secondary, 2 Both (AzaharFrame menu)
    bool pc_scheme = false; ///< AzaharVR: a PC controller scheme: the Move Screens button shows
    int screen_curve = 0;  ///< index of Off, 15, 30, 45, 60, 75, 90 degrees
    std::string immersive_offset = "None";
    bool immersive_offset_set = false;
    // Stats
    bool show_stats = false;
    bool share_buttons = false; ///< Edit Controls' Share Buttons (vr_share_buttons)
    int stats_position = 0; ///< 0 In Front, 1 On Wrist (AzaharFrame statspos)
    /// AzaharVR statsorder: the stats panel's rows, a list per group, in order (stats_rows.h).
    std::vector<std::vector<std::pair<std::string, std::string>>> stats;
    std::string version;
    // Controls
    int controls_page = 0; ///< 0 In Game, 1 Azahar's Window
    /// AzaharVR pchelp: the Controllers row (PC builds only) and its value (vr_controller_type).
    bool controller_type_row = false;
    int controller_type = 0;
    /// AzaharVR pchelp: no drawings of these controllers (no models found, PC builds):
    /// the picture is the help's rows as text, this many on each page (In Game, Azahar's
    /// Window); {0, 0} with drawings.
    std::array<int, 2> controls_text_rows{};
    /// AzaharVR ctlpng: In Game is a picture this tall for its width (0: none), as wide as the
    /// pane.
    float controls_picture_aspect = 0.0f;
    uint8_t controls_scheme = 0; ///< AzaharVR pchelp: the Input::ControllerScheme they are for
    int touchpad_touch = 0; ///< AzaharFrame menuux: 0 Tap for Input, 1 Click for Input
    int bottom_screen_reticle = 0; ///< AzaharFrame mouse: 0 Off, 1 Left, 2 Right, 3 Headset
    int reticle_at_edge = 0;       ///< AzaharFrame mouse: 0 Follow, 1 Snap to Middle
    int reticle_speed = 20;        ///< AzaharFrame reticle: tenths of 1x (5 to 40)
    bool reticle_center = false;   ///< AzaharFrame fixes7: Aim Only While Pressed
    bool reticle_stick = false;    ///< AzaharFrame fixes7: Right Stick Moves Touch
    bool reticle_edge_cstick = false; ///< AzaharFrame kiu: C-Stick at Edge
    EditDevices devices;    ///< AzaharFrame padsui: Edit Controls' devices
    EditPad edit_pad;       ///< a host's own controller on Edit Controls (none: the 3DS)
    std::shared_ptr<const HostPage> host_page; ///< the host's own tab (none: no such tab)
    // Settings
    int scope = 0; ///< 0 Global, 1 Per-Game (AzaharFrame autosave: the menu opens on Per-Game)
    int background = 0; ///< vr_background's value (0 Black, 1 Passthrough, 2 Chroma Key)
    bool menu_pauses_game = true; ///< AzaharVR: vr_menu_pauses_game
    bool passthrough_ok = true; ///< AzaharVR passthrough: the runtime offers Passthrough
    int key_color = 0;          ///< AzaharVR passthrough: vr_chroma_key_color
    bool see_through_sky = false; ///< AzaharVR passthrough: vr_see_through_sky
    bool cpu_narrowed = false;    ///< AzaharVR cpuwide: the session gave fewer CPUs than online
    bool use_all_cpu_cores = true; ///< AzaharVR cpuwide: vr_use_all_cpu_cores
    int face_buttons = 0;
    int pc_face_buttons = 0; ///< AzaharVR: 0 By Label, 1 By Position, 2 Alternate
    int motion_controls = 1;
    int gyro_aim = 0;          ///< AzaharFrame kiugyro: the stored value: 0 Off, 1 Gyro, 2 Light Gun
    int gyro_sensitivity = 10; ///< tenths of 1x (2 to 40)
    int turn_zone = 10;        ///< percent (0 to 30)
    int turn_speed = 10;       ///< tenths of 1x (2 to 40)
    int turn_speed_vertical = 4; ///< AzaharFrame fixa: tenths of 1x (2 to 40)
    bool recoil = true;        ///< AzaharFrame kiugyro: vr_light_gun_recoil
    bool weapon_in_hand = true; ///< AzaharFrame kiuguns: vr_light_gun_weapon
    bool laser_sight = false;   ///< AzaharFrame kiuguns: vr_light_gun_laser
    bool muzzle_flash = true;   ///< AzaharFrame kiuflash: vr_light_gun_flash
    bool projectiles = true;    ///< AzaharFrame kiuflash: vr_light_gun_projectile
    int projectile_size = 100;  ///< percent (50 to 200)
    int projectile_speed = 100; ///< percent (50 to 200)
    int recoil_charged = 100;   ///< AzaharFrame kiufix: percent (0 to 100)
    int recoil_rapid = 50;      ///< percent (0 to 100)
    int weapon_size = 0;        ///< 0 Game Size, 1 Hand Size
    int weapon_scale = 100;     ///< percent (50 to 150)
    bool keep_on_screen = true; ///< AzaharFrame kiuaim3: vr_light_gun_lock
    int grip_frees_aim = 0;     ///< 0 Hold, 1 Toggle
    int turn_zone_from = 1;     ///< 0 Screen Edge, 1 Aim Box
    int weapon_opacity = 100;     ///< AzaharFrame kiuopacity: percent (20 to 100)
    int projectile_opacity = 100; ///< percent (20 to 100)
    int flash_size = 100;         ///< AzaharFrame kiuweap2: Muzzle Flash Size, percent (50 to 300)
    int trigger_layout = 1;       ///< AzaharFrame kiufire: 0 Original, 1 Fire and Power
    int kiu_bottom_screen = 0;      ///< AzaharFrame kiu131: 0 Off, 1 Persistent, 2 Wrist
    int kiu_bottom_size = 160;      ///< percent (50 to 200)
    int kiu_bottom_opacity = 50;   ///< percent (20 to 100)
    bool kiu_bottom_moved = false;  ///< Persistent is off its default place
    int wrist_screen_size = 160; ///< AzaharVR: Screen Layout: Wrist (vr_wrist_screen_size)
    int wrist_screen_opacity = 100;
    int wrist_screen_angle = 100;
    int wrist_screen_along = 0; ///< Arm Position (vr_wrist_screen_arm, -12..12 cm)
    int kiu_wrist_angle = 100; ///< AzaharFrame kiu140 (vr_kiu_wrist_angle)
    int kiu_wrist_along = 0; ///< AzaharFrame kiu140 (vr_kiu_wrist_along)
    int kiu_cutscenes = 1; ///< AzaharFrame kiu140 (vr_kiu_cutscenes)
    int kiu_hud = 1; ///< AzaharFrame kiu140 (vr_kiu_hud)
    int kiu_hud_size = 100; ///< AzaharFrame kiu140 (vr_kiu_hud_size)
    int kiu_hud_opacity = 100; ///< AzaharFrame kiuhs3a (vr_kiu_hud_opacity)
    int kiu_arm = 1; ///< AzaharFrame kiu140 (vr_kiu_arm)
    int kiu_hud_linked = 1; ///< AzaharFrame kiu140 (vr_kiu_hud_linked)
    int kiu_hud_across = 0; ///< AzaharFrame kiu140 (vr_kiu_hud_across)
    int kiu_hud_height = 20; ///< AzaharFrame kiu140 (vr_kiu_hud_height)
    int kiu_bar_across = -20; ///< AzaharFrame kiu140 (vr_kiu_bar_across)
    int kiu_bar_height = 22; ///< AzaharFrame kiu140 (vr_kiu_bar_height)
    int kiu_score_across = 20; ///< AzaharFrame kiu140 (vr_kiu_score_across)
    int kiu_score_height = 22; ///< AzaharFrame kiu140 (vr_kiu_score_height)
    int kiu_subtitle_height = -40; ///< AzaharFrame kiu140 (vr_kiu_subtitle_height)
    int kiu_subtitle_size = 100; ///< AzaharFrame kiu140 (vr_kiu_subtitle_size)
    int kiu_stick_click = 0; ///< AzaharFrame kiucam (vr_kiu_stick_click)
    int kiu_60fps = 0; ///< AzaharFrame kiu60 (vr_kiu_60fps)
    int pd3ds_camera = 0; ///< Optional PokeDaisy 3DS mod (vr_pd3ds_camera)
    int pd3ds_zoom = 0;   ///< Optional PokeDaisy 3DS mod (vr_pd3ds_zoom)
    int poke_hud_upscaling = 0; ///< PokeDaisy's HUD (vr_pokedaisy_hud_upscaling)
    int pd3ds_companion = 0;          ///< vr_pd3ds_companion
    int pd3ds_companion_location = 0; ///< vr_pd3ds_companion_location
    int pd_companion_flat = 0;        ///< pd_companion_flat
    int kiu_hide_off_hand = 1; ///< AzaharFrame kiuhands (vr_kiu_hide_off_hand)
    int kiu_talk_portraits = 1; ///< AzaharFrame kiuaim (vr_kiu_talk_portraits)
    int kiu_talk_portraits_opacity = 50; ///< percent, 20 to 100 (vr_kiu_talk_portraits_opacity)
    int kiu_portraits_linked = 0; ///< AzaharFrame kiuaim (vr_kiu_portraits_linked)
    int kiu_portraits_across = 12; ///< degrees (vr_kiu_portraits_across)
    int kiu_portraits_height = -25; ///< degrees (vr_kiu_portraits_height)
    int kiu_power_menu = 3; ///< AzaharFrame kiuaim (vr_kiu_power_menu)
    int kiu_power_menu_across = 0;    ///< degrees (vr_kiu_power_menu_across)
    int kiu_power_menu_height = -5;    ///< degrees (vr_kiu_power_menu_height)
    int kiu_power_menu_opacity = 50; ///< percent, 20 to 100 (vr_kiu_power_menu_opacity)
    bool kiu_bottom_hud_hearts = true; ///< AzaharFrame kiuhud2 (vr_kiu_bottom_hud_hearts)
    bool kiu_bottom_hud_items = true;  ///< (vr_kiu_bottom_hud_items)
    bool kiu_bottom_hud_popup = true;  ///< (vr_kiu_bottom_hud_popup)
    int wrist_side = 0;             ///< 0 Back, 1 Inside (global)
    int kiu_reticle_size = 30;     ///< percent (30 to 150)
    int kiu_marker_size = 30;       ///< AzaharVR: percent (20 to 100)
    int kiu_view = 0;               ///< AzaharFrame kiu133: Camera, Kiu::FirstPerson::ViewFor
    int kiu_pit_opacity = 20;      ///< percent (20 to 100)
    int kiu_snap_turn = 0;          ///< Turning's shown index (SnapTurnIndexOf), 0 Smooth
    bool angels_intro_shown = false; ///< AzaharFrame kiuweap2: vr_angels_aim_intro_shown
    bool aim_calibrated = false; ///< the running game has a Check Aim map of its own
    bool aim_calibration_ok = false; ///< Check Aim can start (Direct Aim, the reticle read)
    bool show_controllers = true;
    int controllers_in_front = 3; ///< AzaharFrame ctrlfront: 0 Off, 1 Primary, 2 Secondary, 3 Both
    int window_scale = 1; ///< 100, 150, 200 %
    int depth_3d = 50;    ///< AzaharFrame depth3d: 0 to 100 %
    int internal_resolution = 1; ///< AzaharFrame menuux: resolution_factor (0 Auto, 1 to 18)
    bool dynamic_resolution = false;
    int texture_filter = 0;      ///< index into OptionsFor(Id::TextureFilter)
    bool async_shaders = false;
    int accurate_image_copies = 1; ///< AzaharFrame accxfer, xfergpu: 0 Off, 1 Automatic, 2 On
    int fast_forward_speed = 1;  ///< index into OptionsFor(Id::FastForwardSpeed)
    int fast_forward_audio = 1;  ///< Settings::FastForwardAudio, an index of OptionsFor(Id::FastForwardAudio)
    int immersive_mode = 0;      ///< AzaharFrame kiumode: the stored value, 0 to 4 (4 Angel's Aim)
    int margin_x = 4;  ///< AzaharFrame fovaxis: index of Off, 1.1x, 1.2x, 1.3x, 1.4x (across)
    int margin_y = 4;  ///< and up and down
    int game_fov = 60;   ///< 30 to 110 degrees
    int match_camera = 2; ///< AzaharFrame depth, fovonce: 0 Off, 1 Set Once, 2 Always
    int scale_x = 0; ///< AzaharFrame kiu, fov100: percent, -100 to 100
    int scale_y = 0;
    int scale_mode = 1; ///< AzaharFrame fovscale: 0 Stretch, 1 Field of View
    int hud_spacing_x = 100; ///< AzaharFrame hudmove: HUD Spacing, percent, 0 to 150
    int hud_spacing_y = 100;
    /// AzaharFrame fovaxis: the scale rows' "May Warp" note (Layout::ScalesMayWarp)
    bool scale_x_warp = false;
    bool scale_y_warp = false;
    /// AzaharFrame natural: World Scale's slider stop (Layout::kWorldScaleStops; 20 = 100 %,
    /// Automatic) and Follow Screen Size.
    int world_scale_stop = 20;
    bool follow_screen = true;
    bool motion_clarity_immersive = false; ///< AzaharFrame projdef: vr_motion_clarity_immersive
    bool motion_clarity_normal = false;    ///< AzaharFrame fixa: vr_motion_clarity_normal
    bool match_bottom = false; ///< AzaharFrame fixa: vr_motion_clarity_match_bottom
    /// AzaharFrame bfidr: the display's rate, whole Hz, while it is one Black Frame Insertion does
    /// not flash at (MotionClarity::EvenRate); 0 at 120 Hz or not known. Both rows then say so
    /// (a note, never a lock).
    int bfi_uneven_hz = 0;
    bool screen_as_panel = false; ///< AzaharFrame projdef: !vr_screens_in_projection
    int foveated_rendering = 0;      ///< AzaharVR foveation: 0 Off, 1 Low, 2 Medium, 3 High
    int foveation_inner_radius = 40; ///< percent, 10 to 80
    int foveation_middle_radius = 70; ///< percent, 20 to 100
    int foveation_middle_rate = 2;   ///< 0 Full, 1 1/2, 2 1/4, 3 1/8, 4 1/16
    int foveation_outer_rate = 4;    ///< 0 Full, 1 1/2, 2 1/4, 3 1/8, 4 1/16
    unsigned refresh_rates = 0; ///< AzaharVR: RefreshRate::Mask of the rates offered (0: no row)
    int refresh_rate = 0;       ///< an index of RefreshRateOptions(refresh_rates)
    bool gaze_available = false;          ///< Eye tracking available (Steam Frame)
    bool eye_tracked_convergence = false; ///< vr_eye_tracked_convergence
    bool holo_window = false;             ///< vr_holo_window
    int eye_convergence_speed = 25;       ///< vr_eye_convergence_speed (5..100%)
    bool gaze_dim_secondary = false;      ///< vr_gaze_dim_secondary
    int gaze_dim_amount = 70;             ///< vr_gaze_dim_amount (10..90 %)
    // AzaharFrame autosave: the running game's values (Per-Game, else Global)
    bool autosave = false;
    int autosave_every = 2; ///< index into kAutosaveEvery
    int autosave_keep = 3;
    std::vector<AutosaveCard> autosaves; ///< newest first
    std::string undo_load; ///< "Autosave Loaded: 10:12" until Undo Load or the game stops ("" none)
    ModsTabModel mods; ///< AzaharFrame cheatstab: the Mods tab's segments
    HomebrewTabModel homebrew; ///< AzaharFrame emerald
    GamesTabModel games; ///< AzaharVR: the Games tab
    /// Items that cannot change now, and why.
    std::array<Lock, kIdCount> locked{};
    /// AzaharFrame useglobal: per-game rows the running game has its own value for (the scope
    /// control's Per-Game count and Use Global Values for All; AzaharFrame reticle).
    std::array<bool, kIdCount> game_value{};
    CoreCaps core; ///< the running game's console (a 3DS by default)
    int gba_solar_level = 0;      ///< 0..10
    int ds_console_mode = 0;      ///< 0 Automatic, 1 DS, 2 DSi
    int gba_second_screen = 0;    ///< 0 PokeDaisy, 1 GBA DS, 2 Off
    bool gba_allow_editing = false;
    bool gba_rotate_pages = false;
    int gba_map_refresh = 1; ///< index of kMapRefreshFrames
    int layer_depth = 0;          ///< 0..kMaxLevel
    int ds_3d_depth = 100;        ///< 0..100 % (DS 3D scenes)
    bool invert_depth = false;
    int depth_edges = 0;          ///< 0 Stretch, 1 Crop, 2 Overscan, 3 Black
    int depth_on = 0;             ///< 0 both screens, 1 top (Primary), 2 bottom (Secondary)
    bool depth_by_slot = false;   ///< Depth Follows: Primary & Secondary
    bool ds_touch_enabled = true; ///< DS touch input switch
    int ds_screen_rotation = 0;   ///< 0 = 0°, 1 = 90°, 2 = 270°
    int ds_primary_screen = 0;    ///< AzaharVR ds-follow3d: 0 Top Screen, 1 3D Screen
    bool ds_lid_closed = false;   ///< DS lid closed toggle
    // Next-gen 3D graphics settings (per system)
    int game_type = 0;            ///< 0 Auto, 1 2D, 2 3D (Id::HostGameType)
    int stereo_style = 0;         ///< 0 Flat Stereo, 1 3D Diorama
    int dominant_eye = 0;         ///< 0 Balanced, 1 Left, 2 Right
    int diorama_volume = 0;       ///< 0 Flat, 1 Slices, 2 Bas-Relief, 3 Extruded
    int diorama_shadows = 0;      ///< 0 Off, 1 Soft, 2 Strong
    int diorama_auto_depth = 0;   ///< 0 Off, 1 Dynamic, 2 Top-Down Y-Sort
    int hud_depth = 0;            ///< -50..+50
    int convergence = 0;          ///< 3D Convergence -50..+50
    int stereo_debug_tint = 0;    ///< 0 Off, 1 Cyan / Red, 2 Depth Heat, 3 Layer ID
    int synthetic_3d = 0;         ///< 3DS Synthetic 3D: 0 Off, 1 Depth Shift, 2 True 3D
    int camera_zoom = 100;        ///< 3DS experimental 3D world zoom-out (100=Off .. 160=1.60x)
    int camera_pullback = 0;      ///< Immersive 6DoF camera pullback (-100..+300 cm)
    int shader = 0;               ///< 0 Off, 1..6/8 curated shaders, 7 Custom (.slang)
    std::string custom_shader;    ///< filename of active custom .slang / .slangp ("" = none)
    int shader_strength = 100;    ///< 0..100 % shader intensity
    int crt_curvature = 50;       ///< 0..100 % CRT barrel curvature
    bool shader_secondary = true; ///< Apply shader to secondary screen too
    int super_resolution = 0;     ///< 0 Off, 1 AMD CAS, 2 SGSR 1, 3 SGSR 2
    int super_resolution_sharpness = 75; ///< 0..100% sharpness
    int meta_super_resolution = 0; ///< 0 Off, 1 Normal, 2 Quality (Meta Quest MQSR)
    bool has_meta_super_resolution = false; ///< True when XR_FB_composition_layer_settings is active
    int frame_gen = 0;            ///< 0 Off, 1 2x, 2 3x, 3 60, 4 90, 5 120 (LSFG)
    int frame_gen_flow = 75;      ///< 25..100% LSFG optical-flow scale
    int frame_gen_state = 0;      ///< FrameXr::Vis::FrameGenState (live status)
    bool menu_sounds = true;      ///< Subtle VR menu navigation sounds (global)
    bool diorama_shader = false;  ///< Apply shader inside Depth Layers
    int color_correction = 0;     ///< 0 Off, 1 On / DS Lite, 2 DS Phat
    int gb_palette = 0;           ///< 0 Auto, 1..9 curated DMG/GBC palettes
    bool gba_map_split = false;   ///< GBA Depth Layers: false Merged, true Split All
    bool operator==(const MenuModel&) const = default;
};

/// AzaharFrame kiuweap2: the "Angel's Aim Is On" prompt (MenuView::angels_intro): a notice with
/// the states of Weapon in Hand, Muzzle Flash, Projectiles, Recoil and Laser Sight, and its
/// buttons Show Angel's Aim (DialogExtra) and OK (DialogConfirm).
ModsDialog AngelsIntroDialog(const MenuModel& model);

/// The tabs in the rail's order, those that show now.
std::vector<Tab> RailTabs(const MenuModel& model);
/// TabApplies, and for the Games tab whether it has a list to show (GamesTabApplies).
bool TabShown(Tab tab, const MenuModel& model);

/// More3d, Picture and Performance: the Graphics section's rows behind a row (HostRules::behind).
enum class Page { Tabs, SaveSlots, LoadSlots, More3d, Picture, Performance, Count };
/// The page a row opens (Tabs: none), and the row that opens a page (Id::None: not one of these).
constexpr Page PageOf(Id id) {
    return id == Id::More3dSettings        ? Page::More3d
           : id == Id::PictureSettings     ? Page::Picture
           : id == Id::PerformanceSettings ? Page::Performance
                                           : Page::Tabs;
}
constexpr Id RowOf(Page page) {
    return page == Page::More3d        ? Id::More3dSettings
           : page == Page::Picture     ? Id::PictureSettings
           : page == Page::Performance ? Id::PerformanceSettings
                                       : Id::None;
}

/// AzaharFrame autosave: the Settings tab's sections (owner decision, round 2).
/// AzaharVR: Console (DS, GBA and Game Boy games) drawn first.
enum class SettingsSection : int { General, Graphics, Immersive, Console, Count };
/// The sections as they are drawn.
constexpr std::array<SettingsSection, static_cast<int>(SettingsSection::Count)> kSectionOrder{
    SettingsSection::Console, SettingsSection::General, SettingsSection::Graphics,
    SettingsSection::Immersive};
/// The scope the menu opens on: Per-Game (1) whenever the game can have settings of its own.
constexpr int OpeningScope(bool per_game_ok) {
    return per_game_ok ? 1 : 0;
}
/// The section a Settings row is in (General for the rest).
SettingsSection SectionOf(Id id);
/// AzaharVR: the Controls tab's sections: Buttons always, Pointing with a touch screen, Motion with
/// a gyro.
enum class ControlsSection { Buttons, Pointing, Motion, Count };
bool ControlsSectionShown(ControlsSection section, const CoreCaps& core);
/// Whether the section has any row for the running game's console.
bool SectionShown(SettingsSection section, const MenuModel& model);
/// The section Settings shows: `section`, or Console when the console changed (`new_console`) to
/// one that has it, or General when the console does not have `section`.
SettingsSection OpeningSection(SettingsSection section, const MenuModel& model, bool new_console);
/// The rows of the Position tab, or of a section of the Settings tab, in order as they show now
/// (those behind its pages too: DrawnRowIds has them as they are drawn).
std::vector<Id> RowIds(Tab tab, const MenuModel& model,
                       SettingsSection section = SettingsSection::General);
/// The Graphics section's rows as `page` draws them: its own list ends with the rows that open its
/// pages, those with a row behind them. Without HostRules::behind: RowIds.
std::vector<Id> DrawnRowIds(const MenuModel& model, Page page);
/// How many of the section's rows come before this one, for the running game's console.
int RowsBefore(Id id, SettingsSection section, const MenuModel& model);
/// Per-game settings (Azahar's Properties have most of them too): a change in Per-Game is the
/// game's own value; in Global they are locked while the game has one. AzaharFrame reticle: the
/// Controls tab's rows too (ControlsScopeRows).
bool PerGameSetting(Id id);

// ---- AzaharFrame reticle: the scope control (owner's design, round 24) ----------------------
// The Settings, Controls and Position tabs show the same control at their top right: a
// Global | Per-Game toggle (MenuModel::scope, one for the whole menu), a ⋮ menu button whose
// one item is Use Global Values for All, and under the toggle, in Per-Game only, a quiet line
// counting the values this tab has for the game ("2 Per-Game Values"). With no game that can
// have settings of its own the toggle is Global alone. Drawn by TabMenu::DrawScope only.

/// Whether a tab shows the scope control.
constexpr bool TabHasScope(Tab tab) {
    return tab == Tab::Settings || tab == Tab::Controls || tab == Tab::Position;
}
/// The Controls tab's per-game rows (in the order they show; At Edge and Reticle Speed only show
/// while the reticle is on, but are counted and cleared all the same).
const std::vector<Id>& ControlsScopeRows();
/// AzaharFrame kiurows: whether an Aiming row does something only in Kid Icarus: Uprising (it reads
/// that game's memory or feeds Angel's Aim alone): on the Angel's Aim page only, never on the
/// Controls tab, with its saved value untouched.
bool KiuOnlyControlsRow(Id id);
/// AzaharFrame kiu132: every Aiming row as it shows now (Aiming, then what its value and switches
/// bring), the Kid Icarus: Uprising ones only while it is the game: the Angel's Aim page's.
std::vector<Id> AimingRows(const MenuModel& model);
/// AzaharFrame kiuaim: the Controls tab's: those that act in any game.
std::vector<Id> ControlsAimingRows(const MenuModel& model);
/// AzaharFrame kiu132: Angel's Aim's first-person rows as they show now (the Angel's Aim page's):
/// only while a Kid Icarus: Uprising copy Angel's Aim is mapped for is the game
/// (MenuModel::mods.angels_aim.mapped) and Immersive Mode is Angel's Aim.
std::vector<Id> AngelsAimFirstPersonRows(const MenuModel& model);
/// AzaharFrame kiurec: the Immersive Mode choice that carries the Recommended badge (name_chip.h):
/// Angel's Aim (index 3) while Kid Icarus: Uprising is the game and the menu is on its Per-Game
/// scope (MenuModel::mods.angels_aim.shown, scope 1); -1 in every other game and in Global.
int RecommendedModeIndex(const MenuModel& model);
/// The per-game rows of a tab (the Settings tab: of `section`) the running game has its own
/// value for, in order: what the Per-Game tooltip counts and Use Global Values for All clears. On
/// one of the Graphics section's pages its rows alone; the section itself has them all.
std::vector<Id> GameValueRows(const MenuModel& model, Tab tab,
                              SettingsSection section = SettingsSection::General,
                              ModsSegment mods_segment = ModsSegment::Mods, Page page = Page::Tabs);
/// The Per-Game tooltip: "No Per-Game Values Set", "1 Per-Game Value Set", "3 Per-Game Values Set".
std::string GameValueCount(std::size_t n);

/// What the menu looks like now (the host's, changed by the beam and the sticks).
struct MenuView {
    Tab tab = Tab::Main;
    Page page = Page::Tabs; ///< the Main tab's slot lists, the Graphics section's pages
    SettingsSection section = SettingsSection::General; ///< AzaharFrame autosave
    ControlsSection controls_section = ControlsSection::Buttons;
    Target hover;
    Target pressed;
    std::array<float, static_cast<int>(Tab::Count)> scroll{}; ///< dp scrolled down
    /// The Graphics section's pages have their own, so its list is where it was after one.
    std::array<float, static_cast<int>(Page::Count)> page_scroll{};
    Id open_menu = Id::None;  ///< a menu button whose menu is open
    Id tooltip = Id::None;    ///< the one-line explanation of a row
    int tooltip_index = -1;   ///< AzaharFrame modcat: which row's (ModVersion, ModNote, PackNote, ModCompat, PackCompat)
    Id dragging = Id::None;   ///< a slider held: drawn at drag_t
    float drag_t = 0.0f;
    ModsSegment mods_segment = ModsSegment::Cheats; ///< AzaharFrame cheatstab
    ModsPage mods_page = ModsPage::Loaded;          ///< AzaharFrame texui: the Mods segment's page
    TexturesPage textures_page = TexturesPage::Packs; ///< AzaharFrame texui
    std::string open_link; ///< AzaharFrame texui: the link "Open GitHub?" asks about ("" = none)
    /// AzaharFrame scroll: the Cheats list's "For Another Version" section is open (per game,
    /// for the session: MenuPanel)
    bool cheats_other_open = false;
    /// Category headers toggled away from their default open/closed state (per game, session only)
    std::set<std::string> cheats_toggled_groups;
    RemapView remap; ///< AzaharFrame remap: Edit Controls
    /// AzaharFrame compat: "This May Not Work" asked before ModInstall, PackDownload or turning a
    /// Cheat on (`index` the row, `key` its id or name, checked again on the answer).
    struct Confirm {
        Id id = Id::None;
        int index = -1;
        std::string key;
        bool operator==(const Confirm&) const = default;
    } confirm;
    /// AzaharFrame ctgp7: "Requires CTGP-7" shows (an Install Mods row of a CTGP-7 mod was pressed)
    bool requires_ctgp7 = false;
    /// AzaharFrame kiuweap2: the "Angel's Aim Is On" prompt is open (AngelsIntroDialog): OK
    /// closes it, Show Angel's Aim closes it and opens that page
    bool angels_intro = false;
    /// AzaharFrame kiuaim: the Angel's Aim page's open group (AimGroup; -1 the front view), and
    /// its More rows in place of its own (angels_aim_tab.h)
    int aim_group = -1;
    bool aim_more = false;
    /// AzaharFrame ctgp7: the open dialog's checkbox (ModsDialog::check) is ticked; off for each new one
    bool dialog_check = false;
    GamesView games; ///< AzaharVR: the Games tab
    bool operator==(const MenuView&) const = default;
};

/// One of the Graphics section's pages shows.
constexpr bool OnRowsPage(const MenuView& view) {
    return view.tab == Tab::Settings && view.section == SettingsSection::Graphics &&
           RowOf(view.page) != Id::None;
}

/// AzaharFrame menuux: Internal Resolution's choices are 1x to kMaxResolution (the XR screens
/// stop at 8x: renderer_vulkan_xr.cpp); Texture Filter's are these Settings::TextureFilter values
/// (Anime4K is OpenGL only); Fast Forward Speed's these turbo_limit percentages.
constexpr int kMaxResolution = 8;
constexpr std::array<int, 5> kTextureFilters{0, 2, 3, 4, 5};
constexpr std::array<int, 4> kFastForwardSpeeds{150, 200, 300, 400};
/// AzaharFrame menuux: the line under the Touchpad row for its value (0 Tap, 1 Click).
std::string TouchpadSupporting(int value);

/// AzaharFrame autosave: the "Autosaved" label over the top screen's corner (hud.cpp draws it into
/// the toast atlas at its levels of opacity; the menu dump draws it too): a dark pill, the save
/// icon and the word, in `r` (5:1).
void DrawAutosavedLabel(Kit& kit, const Rect& r);

/// The option lists (Azahar for Frame's own strings).
const std::vector<std::string>& OptionsFor(Id id);
/// Internal Resolution: the console's own sizes.
std::vector<std::string> ResolutionOptions(const CoreCaps& core);
/// Second Screen: the game's choices only (core.second_screen_choices), in OptionsFor's order;
/// the row's index counts these. The setting's value of an index, and the index of a value (one
/// the game has not falls to the next it has).
std::vector<std::string> SecondScreenOptions(const CoreCaps& core);
/// Texture Filter's values (Settings::TextureFilter) for the game's console, in the row's order:
/// GB/GBA without Bicubic and ScaleForce (Settings::ShownTextureFilter).
std::vector<int> TextureFiltersFor(const CoreCaps& core);
std::vector<std::string> TextureFilterOptions(const CoreCaps& core);
std::vector<int> ShadersFor(const CoreCaps& core);
std::vector<std::string> ShaderOptions(const CoreCaps& core);
std::vector<std::string> ColorCorrectionOptions(const CoreCaps& core);
/// Depth On's, with Depth Follows.
const std::vector<std::string>& DepthOnOptions(bool by_slot);
/// AzaharVR: the rates offered (RefreshRate::Mask), lowest first.
std::vector<std::string> RefreshRateOptions(unsigned rates);
std::vector<std::string> BottomScreenReticleOptions(bool gaze_available);
int SecondScreenValue(const CoreCaps& core, int index);
int SecondScreenIndex(const CoreCaps& core, int value);
/// AzaharVR passthrough: Background's choices: Black, Passthrough (when the runtime offers it),
/// Chroma Key; the row's index counts these. The setting's value of an index, and the index of a
/// value (Passthrough where it is not offered shows as Black, which is what it shows).
std::vector<std::string> BackgroundOptions(bool passthrough_ok);
int BackgroundValue(bool passthrough_ok, int index);
/// The tooltip of Background's segment `index` as drawn: Passthrough is not drawn where it is
/// not offered, so Chroma Key's segment keeps Chroma Key's tip.
std::string BackgroundOptionTip(bool passthrough_ok, int index);
int BackgroundIndex(bool passthrough_ok, int value);
/// AzaharVR passthrough: See-Through Sky's lock: BackgroundBlack while the Background shows black
/// (Black, or Passthrough where the runtime does not offer it), else None.
Lock SeeThroughSkyLock(bool passthrough_ok, int background);
/// Next-gen 3D: 3D Style's lock: a DS game above 1x keeps Flat Stereo (its hardware renderer
/// gives the Diorama no layers); back from the Diorama is never locked.
Lock StereoStyleLock(const MenuModel& m);
/// The label of an item, as on the menu.
std::string LabelFor(Id id);
/// One short sentence about a setting (the tooltip), or "".
std::string ExplainFor(Id id);
/// With the running game's console: not a 3DS game's text where that names the 3DS.
std::string ExplainFor(Id id, const CoreCaps& core);
/// AzaharFrame xfergpu: a segmented row's tooltip for one of its choices (the beam resting on
/// that segment), or "" when the row has none; its label keeps ExplainFor's.
std::string ExplainOption(Id id, int index);
/// AzaharFrame xfergpu: whether a segmented row has tooltips for its choices (ExplainOption).
bool HasOptionTips(Id id);
/// The tooltip of a locked item.
std::string ExplainLock(Lock lock);
/// A slider's range and step: min, max, step.
struct SliderRange {
    float min = 0.0f, max = 1.0f, step = 1.0f;
};
SliderRange SliderFor(Id id);

/// Where things are on the menu as last drawn: what the host hit tests against (a copy of it can
/// go to another thread with the pixels).
struct MenuLayout {
    struct Hit {
        Rect r;
        Target t;
    };
    struct SliderTrack {
        Id id;
        float x0, x1;
    };
    std::vector<Hit> hits;
    std::vector<SliderTrack> sliders;
    float max_scroll = 0.0f; ///< how far the current tab can scroll (dp)
    /// AzaharFrame cheatstab: one row of the scrolling list (dp): what a stick's tap moves.
    float scroll_step = kRowH;
    /// AzaharFrame scroll: the list's scrollbar as drawn (Valid only while the list overflows),
    /// and whether a dialog over the list holds it still (its scroll is kept for after).
    Scrolling::Bar bar;
    bool scroll_locked = false;
    /// AzaharFrame kiufix: the Controls tab's scroll that brings Aiming to the top (`controls`:
    /// this layout is the Controls tab's Motion section).
    float aiming_scroll = 0.0f;
    bool controls = false;
    GamesList games; ///< the Games tab's list as drawn: GameTile's index is in it
    std::vector<std::pair<int, float>> cut_titles; ///< games whose title is cut, and by how many dp

    /// What is at (x, y) dp.
    Target HitTest(float x, float y) const;
    /// A slider's value (0 to 1) at x dp (-1: no such slider).
    float SliderAt(Id id, float x) const;
};

struct Row; ///< AzaharFrame kiu132: a settings row as drawn (tab_menu.cpp)

class TabMenu {
public:
    /// Draws the controller diagram of `page` into `area` (dp) on the Controls tab (Edit
    /// Controls draws the 3DS itself, ds_drawing.h).
    using DiagramDraw = std::function<void(Kit& kit, const Rect& area, int page)>;

    /// AzaharVR pchelp: the Controls tab's picture as text (MenuModel::controls_text_rows): two
    /// columns of rows this tall, the area as tall as the longer column needs.
    static constexpr float kControlsTextRowH = 24.0f;
    static float ControlsTextHeight(int rows) {
        return static_cast<float>((rows + 1) / 2 + 2) * kControlsTextRowH + 8.0f;
    }

    void SetDiagram(DiagramDraw draw) {
        diagram = std::move(draw);
    }

    /// MenuModel::edit_pad's controller as its host draws it: `place` the drawing's box in
    /// `room` (dp); `anchor` where a target's control is in that box; `draw` it in the box, `lit`
    /// (a target, or -1) lit, with a leader from each target's control to its chip's `ends`;
    /// `glyph` a target's glyph in a chip.
    struct EditPadEnd {
        int target;
        float x, y;
    };
    struct EditPadDraw {
        std::function<Rect(const Rect& room)> place;
        std::function<std::pair<float, float>(const Rect& box, int target)> anchor;
        std::function<void(Kit& kit, const Rect& box, int lit, const std::vector<EditPadEnd>& ends)>
            draw;
        std::function<void(Kit& kit, const Rect& r, int target, uint32_t fg, uint32_t bg)> glyph;
    };
    void SetEditPad(EditPadDraw draw) {
        edit_pad = std::move(draw);
    }

    /// The whole panel, kPanelW x kPanelH dp, from the canvas's top left.
    void Draw(Kit& kit, const MenuModel& model, const MenuView& view);
    const MenuLayout& Layout() const {
        return layout;
    }
    Target HitTest(float x, float y) const {
        return layout.HitTest(x, y);
    }
    float MaxScroll() const {
        return layout.max_scroll;
    }
    float SliderAt(Id id, float x) const {
        return layout.SliderAt(id, x);
    }
    const std::vector<MenuLayout::Hit>& Hits() const {
        return layout.hits;
    }

private:
    void DrawRail(Kit& kit, const MenuModel& model, const MenuView& view);
    void DrawMain(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane);
    void DrawSlots(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane);
    /// AzaharFrame autosave: Load State's Autosave card, and its list when open.
    void DrawAutosaveCard(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& r,
                          const Rect& pane);
    void DrawAutosaveList(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& card);
    void DrawStats(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane);
    void DrawEditControls(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane);
    void DrawControls(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane);
    /// AzaharFrame cheatstab: the Mods tab (mods_tab.cpp) and its segments, each drawn in `area`
    /// (the pane's width, under the segmented button): cheats_tab.cpp, mods_segments.cpp.
    void DrawMods(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane);
    void DrawCheats(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& area);
    void DrawModsList(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& area);
    void DrawTextures(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& area);
    /// The snackbar "Restart the Game to Apply" at the bottom of `area`; returns where a list
    /// over it must end.
    float DrawRestartSnackbar(Kit& kit, const MenuView& view, const Rect& area,
                              const std::string& text = {}); // AzaharFrame catalog3: "" = Restart the Game to Apply
    /// AzaharFrame compat: "Turned Off <names>: ..." with Turn Back On, ending at `bottom`;
    /// returns where a list over it must end.
    float DrawTurnedOffSnackbar(Kit& kit, const MenuView& view, const Rect& area,
                                const std::vector<std::string>& names, float bottom);
    void DrawModsDialog(Kit& kit, const ModsDialog& dialog, const MenuView& view);
    /// AzaharFrame ui3: a snackbar with one action ending at `bottom` (one or two lines); returns
    /// where a list over it must end.
    float DrawActionSnackbar(Kit& kit, const MenuView& view, const Rect& area,
                             const std::string& text, Id action, float bottom);
    /// AzaharFrame ui3: Optimize for Frame's row on a pack's page, from `y`; returns its bottom.
    float DrawOptimizeRow(Kit& kit, const PackOptimize& o, const MenuView& view, const Rect& area,
                          float x0, float x1, float y);
    /// Download Packs, the Textures segment's second page; the list ends at `bottom`.
    void DrawPackDownloads(Kit& kit, const TexturesModel& m, const MenuView& view,
                           const Rect& area, float bottom);
    /// AzaharFrame texparts: a pack's Customize page (mods_segments.cpp); the list ends at `bottom`.
    void DrawTextureParts(Kit& kit, const TexturePartsModel& m, const MenuView& view,
                          const Rect& area, float bottom);
    /// AzaharFrame zipinstall: Install from Zip's page (mods_segments.cpp); the list ends at `bottom`.
    void DrawZip(Kit& kit, const ZipModel& m, const MenuView& view, const Rect& area, float bottom);
    /// AzaharFrame ctgp7: the CTGP-7 segment (ctgp7_tab.cpp)
    void DrawCtgp7(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& area);
    /// AzaharFrame kiufix: the Angel's Aim segment (angels_aim_tab.cpp)
    void DrawAngelsAim(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& area);
    /// Optional PokeDaisy 3DS segment (pokedaisy_tab.cpp)
    void DrawPokeDaisy(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& area);
    /// AzaharFrame ctgp7b: rows of catalog mods (`rows`: indices of model.mods.mods.available) in
    /// `list`, `c` the content's edges (mods_segments.cpp): Install Mods' list and the CTGP-7
    /// segment's Mods for CTGP-7. Sets the list's scroll.
    void DrawOfferList(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& area,
                       const Rect& c, const Rect& list, const std::vector<int>& rows,
                       const OfferListOptions& opt);
    /// AzaharFrame ctgp7b: how tall DrawOfferList's rows are, all of them
    float OfferListHeight(const Kit& kit, const ModsListModel& m, const Rect& c,
                          const std::vector<int>& rows, const OfferListOptions& opt) const;
    void DrawHomebrew(Kit& kit, const MenuModel& model, const MenuView& view,
                      const Rect& pane); ///< AzaharFrame emerald: homebrew_tab.cpp; ui3: the Homebrew tab
    void DrawGames(Kit& kit, const MenuModel& model, const MenuView& view,
                   const Rect& pane); ///< AzaharVR: games_tab.cpp
    void DrawGameTile(Kit& kit, const GamesTabModel& m, const MenuView& view, int index,
                      const Target& focused, const Rect& r, const Rect& clip);
    Rect games_menu_at_{}; ///< the three dots of the tile whose Options is open
    void DrawHomebrewDialog(Kit& kit, const HomebrewDialog& dialog,
                            const MenuView& view); ///< AzaharFrame emhb: homebrew_tab.cpp
    /// AzaharFrame ui2: Install from Zip at a download page's bar end.
    void DrawZipButton(Kit& kit, const MenuView& view, const Rect& area, ZipTarget target,
                       bool enabled);
    void DrawRows(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane);
    /// AzaharFrame kiu132: DrawRows' rows from `y` in `list` (`c` the content's edges, controls
    /// from `control_x0`); a menu button with its menu open leaves its place in `open_anchor`.
    /// Returns where the rows end. DrawOpenMenu draws that menu over everything, last.
    float DrawRowItems(Kit& kit, const MenuModel& model, const MenuView& view,
                       const std::vector<Row>& rows, const Rect& c, const Rect& list, float y,
                       float control_x0, Rect& open_anchor, int& open_selected,
                       float row_h = kRowH);
    void DrawOpenMenu(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane,
                      const Rect& open_anchor, int open_selected);
    /// AzaharFrame kiuaim: `ids` as rows from `y` (the Angel's Aim page's); returns their end.
    float DrawAimRows(Kit& kit, const MenuModel& model, const MenuView& view,
                      const std::vector<Id>& ids, const Rect& c, const Rect& list, float y,
                      Rect& open_anchor, int& open_selected);
    /// AzaharFrame reticle: the scope control at the top right of `c` (the pane's content);
    /// returns its left edge. DrawScopeMenu draws its ⋮ menu when open (last, over the rest).
    float DrawScope(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& c,
                    const Rect& pane, const Rect* clip = nullptr); // kiu132: hits within `clip`
    void DrawScopeMenu(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane);
    void DrawTooltip(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane);
    /// AzaharFrame scroll: the scrollbar of the list in `list` (hanging off `right`), only when
    /// it overflows: slim at rest, wider with a beam on it, the primary colour while held. Its
    /// hit strip goes in as Id::Scrollbar and the bar in layout.bar.
    void DrawScrollbar(Kit& kit, const MenuView& view, const Rect& list, float right,
                       float content_h, float max_scroll, float scroll);
    State StateOf(const MenuView& view, Target t, bool enabled = true) const;
    void AddHit(const Rect& r, Target t, const Rect& clip);

    DiagramDraw diagram;
    EditPadDraw edit_pad;
    MenuLayout layout;
    Rect scope_more_; ///< AzaharFrame reticle: the ⋮ button as last drawn (its menu's anchor)
    /// Where each row's label is (the tooltip goes over it).
    struct Anchor {
        Id id;
        float x, y;
        Lock lock;
        int index = -1;   ///< AzaharFrame useglobal: UseGlobal's row
        float cx = -1.0f; ///< the tooltip's centre when not over the label
        std::string text; ///< AzaharFrame reticle: the tooltip's own text (else the row's)
        bool below = false; ///< AzaharFrame reticle: under `y` (the scope toggle's bottom)
    };
    std::vector<Anchor> anchors;
};

/// AzaharFrame compat: "This May Not Work" for the row `view.confirm` names (kind None when the
/// row is gone, changed, or fits after all). The body comes from the row (ModOffer, PackOffer) or
/// the cheat's version note (CheatMismatchBody).
ModsDialog CompatConfirmDialog(const MenuModel& model, const MenuView& view);
/// AzaharFrame compat: what answering it allows (kAnywayOtherVersion | kAnywayUnscanned), 0 none.
int CompatConfirmFlags(const MenuModel& model, const MenuView& view);
/// AzaharFrame ctgp7b: the Mods list's question as drawn: the Qt side's, "This May Not Work", or
/// "Open <host>?" for a link (kind None: none). The CTGP-7 segment shows it under its own.
ModsDialog ModsDialogFor(const MenuModel& model, const MenuView& view);

} // namespace FrameXr::Menu
