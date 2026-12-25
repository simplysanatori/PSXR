// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_rows.h"

#include <algorithm>
#include <atomic>
#include <string>

#include "frame_xr/input/controls_in_use.h" // PSXR next-scale: World Scale's tooltip
#include "vr/post/post_shaders.h"

namespace PSXR::VR::SharedMenu {

const char* ConsoleName(const Menu::CoreCaps& caps) {
    switch (caps.kind) {
    case Common::AltCore::CoreKind::PS1:
        return "PS1";
    case Common::AltCore::CoreKind::PSP:
        return "PSP";
    default:
        return "PS2";
    }
}

namespace {

using Menu::Id;
using UI::SettingId;

static_assert(static_cast<std::size_t>(Menu::kIdCount) <=
              std::tuple_size_v<decltype(Menu::CoreCaps{}.host_rows)> * 64);
static_assert(static_cast<int>(Menu::Tab::Count) <= 32);

// The run that proves a row by controller input: builds/next-rows-scratch/gates.py's rows run on
// each console (xrmock with valve/frame_controller actions, a PS1, PS2 and PSP game running):
// the beam on the row as the menu draws it, the write logged, then the reader's own log line.
// gates.py fails a row shown on a console that its run doesn't use.
constexpr const char* kGate = "gate rows-<console>: beam, write, the reader's log line";
// A row whose drawing is the window lane's: the gate proves the beam and the write only.
constexpr const char* kWindowLane = "gate rows-<console>: beam and write only (the window lane draws it)";

// The Console section's button for the running game (a literal: the drawing thread reads it).
std::atomic<const char*> g_console_button{""};
std::atomic<bool> g_has_window{false}; ///< PSXR next-files (SetHasWindow)

const std::vector<RowEntry> kRows = {
    // Main tab: the tiles (Azahar's), each a shell action.
    {Id::QuickSave, SettingId::None, Kind::Action, "vr_shell.cpp QuickSave (Request SaveState, quick)",
     "gate main-<console> (tile)"},
    {Id::QuickLoad, SettingId::None, Kind::Action, "vr_shell.cpp QuickLoad (Request LoadState, quick)",
     "gate main-<console> (tile)"},
    {Id::SaveState, SettingId::None, Kind::Action, "vr_shell.cpp Request(SaveState, slot)",
     "gate main-<console> (tile, then Slot 2)"},
    {Id::LoadState, SettingId::None, Kind::Action, "vr_shell.cpp Request(LoadState, slot)",
     "gate main-<console> (tile, then Slot 2)"},
    {Id::Screenshot, SettingId::None, Kind::Action, "vr_shell.cpp Screenshot (CoreCommand::Screenshot)",
     "gate main-<console> (tile)"},
    {Id::Restart, SettingId::None, Kind::Action, "vr_shell.cpp Request(Reset)", "gate main-<console> (tile)"},
    {Id::CloseGame, SettingId::None, Kind::Action, "vr_shell.cpp Stop (CoreCommand::Unload)",
     "gate main-<console> (tile, then Play on the Games tab)"},
    {Id::SwitchToFlat, SettingId::None, Kind::Action, "PsxrVrHost switch_to_flat (desktop only)",
     "gate main-<console> (tile)"},
    {Id::AzaharWindow, SettingId::None, Kind::Action,
     "vr_shell.cpp Action::Window (pcsx2-qt/PSXR FrameMirror::SetMenuWindow, desktop only)",
     "the window lane's gate window (tile, the window by beam, B back to the menu)"},
    // Settings, General: Azahar's About (Help), in PSXR's Window as Azahar's is in its window.
    {Id::AboutApp, SettingId::None, Kind::Action,
     "vr_shell.cpp Action::About -> PsxrWindow::ShowAbout (FrameMirror::SetMenuWindow, then "
     "MainWindow::onAboutActionTriggered; desktop only)",
     "gate about-<console>: beam, the window and pcsx2-qt's About in the window's capture, B"},
    {Id::MoreSettings, SettingId::None, Kind::Action,
     "vr_shell.cpp Action::MoreSettings -> PsxrWindow::ShowSettings (FrameMirror::SetMenuWindow, "
     "then MainWindow's Settings; desktop only)",
     "gate more-<console>: beam, the window and pcsx2-qt's Settings in the window's capture, B"},
    // Position: Azahar's Reset Position button, its size and curve rows.
    {Id::ResetPosition, SettingId::None, Kind::Action,
     "vr_shell.cpp recentre -> session.cpp Recentre (screen back in front of the head)", kGate},
    {Id::PrimaryScreenSize, SettingId::Size, Kind::Slider,
     "session.cpp place_screen (VR/screen_height, % of 1.0 m)", kGate},
    {Id::ScreenShape, SettingId::AspectRatio, Kind::Menu,
     "session.cpp place_screen (VR/aspect_ratio): the screen's and the Diorama's shape", kGate},
    {Id::ScreenCurve, SettingId::ScreenCurve, Kind::Slider,
     "session.cpp cylinder layer (VR/screen_curve, degrees)", kGate},
    // Controls: Show Controllers (the drawing is the window lane's).
    {Id::ShowControllers, SettingId::ShowControllers, Kind::Switch,
     "VR/show_controllers (the window lane draws the controllers)", kWindowLane},
    {Id::ControllersInFront, SettingId::ControllersInFront, Kind::Choice,
     "VR/controllers_in_front (the window lane draws the controllers)", kWindowLane},
    // Settings, Console: the console's own button (PLAN-2: PSXR's Window took its Main tile).
    // PS1 and PS2; the PSP has no Home here.
    {Id::HostConsoleButton, SettingId::None, Kind::Action,
     "vr_shell.cpp Analog (CoreCommand::Analog -> PsxrVrHost Pad::SetControllerState PAD_ANALOG; PS1: "
     "input id PSXR_DEVICE_ID_JOYPAD_ANALOG)",
     "gate rows-ps2: beam, PCSX2's OSD 'Analog light is now on/off'"},
    // Stats tab: the 17 stats under these rows are stats_source.cpp's (vr_shell.cpp FillStats).
    {Id::ShowStats, SettingId::ShowStats, Kind::Switch,
     "VR/show_stats (the window lane draws the panel)", kWindowLane},
    {Id::StatsPosition, SettingId::StatsPosition, Kind::Choice,
     "VR/stats_position (the window lane draws the panel)", kWindowLane},
    {Id::WristSide, SettingId::WristSide, Kind::Choice,
     "VR/wrist_side (the window lane's wrist displays)", kWindowLane},
    // Settings, General
    {Id::WindowScale, SettingId::WindowScale, Kind::Choice,
     "frame_mirror.cpp WindowSizeFor and PanelScale (VR/window_scale)", kGate},
    {Id::MenuPausesGame, SettingId::MenuPausesGame, Kind::Switch,
     "vr_shell.cpp ApplyPause (VR/menu_pauses_game)", kGate},
    // PSXR next-picture: Azahar's Background and Key Colour (Settings, General; per game)
    {Id::Background, SettingId::Background, Kind::Choice,
     "session.cpp: Passthrough's clear square and the alpha blend mode, or the extension's layer; "
     "Chroma Key's quad (VR/background)",
     "gate bg-<console>: the layers and blend mode in xrmock's trace (XRMOCK_ALPHA_BLEND=1 and not)"},
    {Id::KeyColor, SettingId::KeyColor, Kind::Choice,
     "session.cpp: the Backdrop image's colour under Chroma Key (VR/chroma_key_color)",
     "gate bg-<console>: the key quad's picture (xrmock's dump of what it shows)"},
    // PSXR next-picture: Azahar's Black Frame Insertion, the Graphics section's (the screen layers)
    {Id::MotionClarityNormal, SettingId::MotionClarityNormal, Kind::Switch,
     "session.cpp: MotionClarity's scheduler, the black backing under the screen, the screen "
     "collapsed on dark refreshes (VR/motion_clarity_normal)",
     "gate bfi-<console>: the backing and collapsed screen in xrmock's trace, the log's "
     "Motion Clarity line"},
    // PSXR next-picture: Azahar's Use All CPU Cores (only where the session narrowed the CPUs)
    {Id::UseAllCpuCores, SettingId::UseAllCpuCores, Kind::Switch,
     "PsxrDesktop.cpp ApplyCpuCores: Common::CpuAffinity::Apply, then PCSX2's own thread placement "
     "again (VR/use_all_cpu_cores)",
     "gate cpu-<console> under taskset -c 0-4: every thread's Cpus_allowed_list before and after"},
    {Id::DownloadGameCovers, SettingId::DownloadGameCovers, Kind::Switch,
     "covers/cover_feed.cpp (VR/download_game_covers)",
     "the mods lane's covers run (switch on: covers come)"},
    {Id::FastForwardSpeed, SettingId::FastForwardSpeed, Kind::Choice,
     "CoreControl::SetFastForwardSpeed (libretro pacing; PCSX2 TurboScalar)",
     "gate rows-<console>: the write, then View + Right Trigger: the game's frames over the time"},
    {Id::FastForwardAudio, SettingId::FastForwardAudio, Kind::Menu,
     "PsxrCoreHost CoreAudio, PCSX2 SPU2 stretch (desktop); vr/audio Mixer (Android)",
     "gate rows-<console>: the write, then View + Right Trigger: the sound's line"},
    // PSXR next-controls: Azahar's Saves rows (vr_shell.cpp's autosaves, vr/shell/autosave.h)
    {Id::Autosave, SettingId::Autosave, Kind::Switch,
     "vr_shell.cpp AutosaveTick, menu open, quit (VR/autosave)",
     "cgates.py autosave-<console>: the switch, then the timer's autosave in the log and its file"},
    // Azahar draws it as a slider of five stops (the panel writes the stop when it is let go);
    // PSXR's value is one of the five minutes, a choice (the Qt page's buttons).
    {Id::AutosaveEvery, SettingId::AutosaveEvery, Kind::Choice,
     "vr_shell.cpp AutosaveTick (VR/autosave_every, minutes)",
     "cgates.py autosave-<console>: the write, then the timer's autosave after that many minutes"},
    {Id::AutosaveKeep, SettingId::AutosaveKeep, Kind::Slider,
     "autosave.cpp Prune after each autosave (VR/autosave_keep)",
     "cgates.py autosave-<console>: the write, then the card's list as long as Keep"},
    // Settings, Graphics: the 3D rows the running core has
    {Id::Depth3d, SettingId::ThreeDDepth, Kind::Slider,
     "stereo_screen.cpp (VR/3d_depth); in Immersive immersive_window.cpp Apply (VR/immersive_depth)", kGate},
    {Id::Synthetic3d, SettingId::ThreeDConversion, Kind::Choice,
     "stereo_screen.cpp (VR/3d_conversion)", kGate},
    {Id::HudDepth, SettingId::HudDepth, Kind::Slider, "stereo_screen.cpp (VR/hud_depth)", kGate},
    {Id::Convergence, SettingId::Convergence, Kind::Slider, "stereo_screen.cpp (VR/convergence)", kGate},
    {Id::EyeTrackedConvergence, SettingId::EyeTrackedConvergence, Kind::Switch,
     "gaze_probe.cpp Follow (VR/eye_tracked_convergence; shown where the runtime has eye tracking)",
     "gate eyes-<console>-<kind>: the beam, then the picture at a scripted gaze"},
    {Id::EyeConvergenceSpeed, SettingId::EyeConvergenceSpeed, Kind::Slider,
     "eye_convergence.cpp Ease (VR/eye_convergence_speed)",
     "gate eyes-<console>-<kind>: the pace at two speeds"},
    {Id::HoloWindow, SettingId::WindowParallax, Kind::Switch,
     "stereo_screen.cpp ZBufferFor parallax (VR/window_parallax)", kGate},
    {Id::CameraZoom, SettingId::ThreeDFov, Kind::Slider, "stereo_screen.cpp <prefix>_3d_fov (VR/3d_fov)", kGate},
    {Id::DominantEye, SettingId::DominantEye, Kind::Choice,
     "stereo_screen.cpp <prefix>_dominant_eye, ZBufferFor (VR/dominant_eye)", kGate},
    // Settings, Graphics: the picture
    {Id::InternalResolution, SettingId::InternalResolutionPs2, Kind::Menu,
     "stereo_screen.cpp ScaleFor (VR/internal_resolution_ps1, _ps2, _psp)", kGate},
    {Id::TextureFilter, SettingId::TextureFilterPs2, Kind::Choice,
     "stereo_screen.cpp TextureFilterCoreOptions (VR/texture_filter_ps1, _ps2, _psp)", kGate},
    {Id::OptimizePreset, SettingId::None, Kind::Action,
     "vr_shell.cpp Optimize: Azahar's probe over 10 judged seconds (dynamic_res.cpp NoteSecond), then "
     "VR/internal_resolution_* and VR/dynamic_resolution",
     "gate optimize-<console>: beam, the measuring, both writes, the size the game draws at"},
    {Id::DynamicResolution, SettingId::DynamicResolution, Kind::Switch,
     "dynamic_res.cpp, Azahar's controller: the drop to stereo_screen.cpp ScaleFor (VR/dynamic_resolution)",
     "gate rows-<console> (the write), dynres-<console>: down a step under load, back up after"},
    {Id::RefreshRate, SettingId::RefreshRate, Kind::Choice,
     "session.cpp FollowRefreshRate (VR/refresh_rate)", kGate},
    {Id::SuperResolution, SettingId::SuperResolution, Kind::Choice,
     "post/super_res (VR/super_resolution)", kGate},
    {Id::SuperResolutionSharpness, SettingId::SuperResolutionSharpness, Kind::Slider,
     "post/super_res (VR/super_resolution_sharpness)", kGate},
    {Id::FrameGen, SettingId::FrameGen, Kind::Choice, "framegen/frame_gen (VR/frame_gen)", kGate},
    {Id::FrameGenFlow, SettingId::FrameGenFlow, Kind::Slider, "framegen/frame_gen (VR/frame_gen_flow)", kGate},
    {Id::FoveatedRendering, SettingId::FoveatedRendering, Kind::Choice,
     "pcsx2 GSFoveationVK (VR/foveated_rendering; PS2 only, its line in emulog.txt)", kGate},
    {Id::FoveationInnerRadius, SettingId::FoveationInnerRing, Kind::Slider, "foveation", kGate},
    {Id::FoveationMiddleRadius, SettingId::FoveationMiddleRing, Kind::Slider, "foveation", kGate},
    {Id::FoveationMiddleRate, SettingId::FoveationMiddleRate, Kind::Choice, "foveation", kGate},
    {Id::FoveationOuterRate, SettingId::FoveationOuterRate, Kind::Choice, "foveation", kGate},
    {Id::Shader, SettingId::Shader, Kind::Menu, "post/post_process (VR/shader)", kGate},
    {Id::ShaderStrength, SettingId::ShaderStrength, Kind::Slider, "post/post_process (VR/shader_strength)", kGate},
    {Id::CrtCurvature, SettingId::CrtCurvature, Kind::Slider, "post/post_process (VR/crt_curvature)", kGate},
    {Id::DioramaShader, SettingId::DioramaShader, Kind::Switch,
     "diorama/layer_shader (VR/diorama_shader)", kGate},
    // Settings, Graphics: a 2D game's layers (the Diorama)
    {Id::HostGameType, SettingId::GameType, Kind::Choice,
     "stereo_screen.cpp GameType, diorama_settings.cpp StateNow (VR/game_type)", kGate},
    {Id::LayerDepth, SettingId::LayerSeparation, Kind::Slider, "diorama (VR/layer_separation)", kGate},
    {Id::StereoStyle, SettingId::StereoStyle, Kind::Choice, "diorama (VR/stereo_style)", kGate},
    {Id::DioramaVolume, SettingId::LayerThickness, Kind::Choice, "diorama (VR/layer_thickness)", kGate},
    {Id::DioramaShadows, SettingId::DioramaShadows, Kind::Choice, "diorama (VR/diorama_shadows)", kGate},
    {Id::DioramaAutoDepth, SettingId::AutoDepth, Kind::Choice, "diorama (VR/auto_depth)", kGate},
    {Id::InvertDepth, SettingId::InvertDepth, Kind::Switch, "diorama (VR/invert_depth)", kGate},
    {Id::DepthEdges, SettingId::EdgeFill, Kind::Choice, "diorama (VR/edge_fill)", kGate},
    // Settings, Immersive
    {Id::ImmersiveMode, SettingId::ImmersiveMode, Kind::Menu,
     "stereo_screen.cpp ImmersiveActive (VR/immersive_mode)", kGate},
    // PSXR next-scale: Azahar VR's World Scale, eased into the core's units a metre
    {Id::WorldScale, SettingId::WorldScale, Kind::Slider,
     "stereo/world_scale.cpp (PSXR_GET_WORLD_SCALE), stereo_screen.cpp <prefix>_world_scale "
     "(VR/world_scale)", kGate},
    // Azahar VR's, for a picture that is a window of the game's own (the PS2)
    {Id::FillView, SettingId::None, Kind::Action,
     "vr_shell.cpp FillView: immersive_window.cpp Fill, once (VR/immersive_size, VR/immersive_scale_x)", kGate},
    {Id::ImmersiveOffset, SettingId::None, Kind::Action,
     "stereo/immersive_window.cpp Turn (VR/immersive_offset_x, _y): the value, and its Reset", kGate},
    {Id::ScaleX, SettingId::ImmersiveScaleX, Kind::Slider,
     "stereo/lens_scale.cpp (PSXR_GET_LENS_SCALE; VR/immersive_scale_x)", kGate},
    {Id::ScaleY, SettingId::ImmersiveScaleY, Kind::Slider,
     "stereo/lens_scale.cpp (PSXR_GET_LENS_SCALE; VR/immersive_scale_y)", kGate},
    // PSXR n-immersive
    {Id::CameraPullback, SettingId::CameraPullback, Kind::Slider,
     "stereo_screen.cpp <prefix>_camera_pullback (VR/camera_pullback)", kGate},
    {Id::HudSpacingX, SettingId::HudSpacingX, Kind::Slider,
     "stereo_screen.cpp <prefix>_hud_spacing_x (VR/hud_spacing_x)", kGate},
    {Id::HudSpacingY, SettingId::HudSpacingY, Kind::Slider,
     "stereo_screen.cpp <prefix>_hud_spacing_y (VR/hud_spacing_y)", kGate},
};

// Every id of tab_menu.h that isn't a row of kRows is in one of the three lists below, once
// (shared_menu_test checks it): drawn and handled elsewhere, left out with its reason, or another
// console's. A row moves from kLeftOut to kRows when PSXR has it.
constexpr const char* kOneScreen = "PSXR shows one screen: there is no second screen";

const std::vector<LeftOut> kLeftOut = {
    // Main and Position
    {{Id::SwapScreens, Id::ScreenLayout, Id::SecondaryScreenSize, Id::FreeScreenPosition,
      Id::MoveScreens, Id::ScreenGap, Id::GazeDimSecondary, Id::GazeDimAmount,
      Id::WristScreenSize, Id::WristScreenOpacity, Id::WristScreenAngle, Id::WristScreenAlong},
     "Position tab: Swap Screens, Screen Layout, Secondary Screen Size, Detach Screens, Move "
     "Screens, Screen Gap, the gaze-dimmed secondary screen, the wrist screen",
     kOneScreen},
    {{Id::MoveScreensMode}, "Position tab: Move Screens (the PC schemes' button)",
     "Azahar's PC builds only (Quest, Index and Vive controllers, whose grips are L and R); PSXR "
     "builds for the Frame and the Android host"},
    // Controls
    {{Id::FaceButtons}, "Controls tab: Face Buttons",
     "the Frame's choices are Nintendo's and Xbox's labels (the Frame's four are the PlayStation "
     "diamond already)"},
    {{Id::PcFaceButtons}, "Controls tab: Face Buttons (Quest, XR Elite, Index)",
     "its By Label writes nothing in PSXR (PSXR's row is By Position and Alternate), and xrmock "
     "runs the Frame's controllers only"},
    {{Id::ControllerType}, "Controls tab: Controllers",
     "Azahar's PC builds only (which controllers its help draws); PSXR builds for the Frame and "
     "the Android host"},
    {{Id::ControlsPage}, "Controls tab: the pages (In Game / Azahar's Window)",
     "PSXR has one table for the game; the window has no pad of its own. Edit Controls is in "
     "(menu_edit.cpp, vr_shared 0011), the picture too (controls_page GetPadPicture)"},
    {{}, "Settings, Console: Home on PSP", "the PSP core has no Home input"},
    {{Id::UseDevice}, "Controls tab: Use This Device",
     "PSXR's Edit Controls has the controllers only (menu_edit.cpp), no keyboard or mouse device"},
    // Settings, General
    {{Id::MenuSounds}, "Settings, General: Menu Sounds",
     "where its sounds come from is the owner's call"},
    {{Id::ReportProblem}, "Settings, General: Report a Problem", "hidden (PLAN-2)"},
    // Settings, Graphics
    {{Id::MetaSuperResolution}, "Settings, Graphics: Meta Super Resolution",
     "Quest's XR_FB_composition_layer_settings; PSXR's Android host doesn't ask for it"},
    // A choice or a stat, not a row (the row is in): no id.
    {{}, "Settings, Graphics: Edge Fill's Overscan",
     "the cores hand over the shown picture, nothing past its edge: not offered (HostEdgeFills; "
     "the row itself is in)"},
    {{Id::SeeThroughSky}, "Settings, Graphics: See-Through Sky",
     "the cores mark no sky in their pictures"},
    {{Id::StereoDebugTint}, "Settings, Graphics: the Diorama's debug tint",
     "a debug view PSXR's Diorama hasn't"},
    {{Id::ShaderSecondary}, "Settings, Graphics: Shader on the secondary screen", kOneScreen},
    {{Id::ExperimentalHeader}, "Settings, Graphics and Immersive: the Experimental subheader",
     "PSXR's Graphics layout has no subheader over the 3D rows: a 2D game shows its layers' rows "
     "there, a 3D game its 3D rows; the same id would show it over HUD Spacing's in Immersive (its "
     "tooltips say Experimental)"},
    {{Id::MotionClarity}, "Settings, Immersive: Black Frame Insertion (the Full modes')",
     "PSXR's Immersive picture is a projection layer drawn for the eyes; Azahar never flashes one "
     "(app.cpp: not with proj_mode)"},
    {{Id::MatchBottom, Id::MatchBottomNormal}, "Settings, Graphics and Immersive: Match Bottom "
     "Screen Brightness", kOneScreen},
    // Settings, Immersive
    {{Id::ScaleMode, Id::MarginX, Id::MarginY, Id::FollowScreen},
     "Settings, Immersive: Scale Mode, Render Margin, Follow Screen Size",
     "PS1 and PSP games are drawn for the headset's whole view, with no screen to size; a PS2 "
     "game's window is always sized as Scale Mode's Field of View (more of the world; Render Margin "
     "is Stretch's), and the world keeps its scale at every size"},
    {{Id::GameFov, Id::MatchCamera}, "Settings, Immersive: Immersive Game FOV, Detect Game FOV",
     "PS1 and PSP are drawn at the headset's field of view, a PS2 game's own is in its profile; no "
     "game FOV to set or detect"},
    {{Id::ScreenAsPanel}, "Settings, Immersive: Primary Screen as Panel",
     "PSXR's Immersive picture is always the projection layer it was drawn for"},
    // Mods tab
    {{Id::CheatsWindow}, "Mods tab: Azahar's cheat editor in its window",
     "Add Cheat and Install from File do it in the menu; pcsx2-qt's cheats are its own page"},
    {{Id::DialogCheck}, "Mods tab: a dialog's checkbox",
     "Azahar's CTGP-7 and homebrew dialogs only (Also Delete Save Data); PSXR's have none"},
};

const std::vector<OtherPlace> kOtherPlaces = {
    {Id::None, "nothing under the beam"},
    {Id::TabButton, "menu_panel.cpp Click: the rail"},
    {Id::Continue, "menu_panel.cpp Click: closes the menu"},
    {Id::SlotsBack, "menu_panel.cpp Click: the slot pages' back arrow, and the Graphics pages'"},
    {Id::More3dSettings, "menu_panel.cpp Click: opens its page (HostBehind has its rows)"},
    {Id::PictureSettings, "menu_panel.cpp Click: opens its page"},
    {Id::PerformanceSettings, "menu_panel.cpp Click: opens its page"},
    {Id::Slot, "menu_panel.cpp Click: Save State and Load State's slots"},
    {Id::AutosaveCard, "menu_panel.cpp Click: Load State's Autosave card (menu_host.cpp shows it)"},
    {Id::AutosaveEntry, "menu_panel.cpp Click: the card's list"},
    {Id::AutosaveSettings, "menu_panel.cpp Click: Autosave: Off's Settings"},
    {Id::UndoLoad, "menu_panel.cpp Click: the snackbar's Undo Load"},
    {Id::ImmersiveOffsetReset, "menu_panel.cpp Click: Immersive Offset's Reset"},
    {Id::Scope, "menu_panel.cpp Click: Global / Per-Game"},
    {Id::ScopeMore, "menu_panel.cpp Click: Use Global Values for All"},
    {Id::SettingsSection, "menu_panel.cpp Click: the Settings sections"},
    {Id::UseGlobal, "menu_panel.cpp: a row's Use Global Value (Use Global Values for All)"},
    {Id::Scrollbar, "menu_panel.cpp Click: a long list's scrollbar"},
    {Id::DialogExtra, "menu_panel.cpp: a dialog's third button (the memory question's)"},
    {Id::DialogConfirm, "menu_panel.cpp and menu_mods.cpp: a question's yes"},
    {Id::DialogCancel, "menu_panel.cpp and menu_mods.cpp: a question's no"},
    {Id::ControlsSection, "the Controls tab's one section (Buttons): no section buttons"},
    {Id::SavesHeader, "menu_host.cpp: over Autosave"},
    {Id::GamesHeader, "menu_host.cpp: over Download Game Covers"},
    {Id::HelpHeader, "menu_host.cpp: over About"},
    {Id::DownloadThumbnails, "menu_host.cpp: under Download Game Covers (the covers feed asks)"},
    {Id::EditControls, "menu_edit.cpp: Edit Controls"},
    {Id::RemapChip, "menu_edit.cpp: a control's chip"},
    {Id::RemapCancel, "menu_edit.cpp: stop listening"},
    {Id::RemapReset, "menu_edit.cpp: Reset to Default"},
    {Id::RemapDone, "menu_edit.cpp: Done"},
    {Id::EditDevice, "menu_edit.cpp: the controller's row"},
    {Id::ShareButtons, "menu_edit.cpp: Share Buttons (VR/share_buttons)"},
    {Id::GameTile, "menu_panel.cpp GamesClick: a game's tile"},
    {Id::GameOptions, "menu_panel.cpp GamesAction: a tile's three dots"},
    {Id::GameChip, "menu_panel.cpp GamesClick: the system chips"},
    {Id::GamesSort, "menu_panel.cpp GamesClick: Sort"},
    {Id::GameOption, "menu_panel.cpp Click, GamesAction: a tile's Options (Use My Own Image too)"},
    {Id::GamesSearch, "menu_panel.cpp GamesClick: the search field (menu_keyboard.cpp)"},
    {Id::GamesSearchChip, "menu_panel.cpp GamesClick: a search chip"},
    {Id::GamesSearchClear, "menu_panel.cpp GamesClick: clears the search"},
    {Id::GamesAddFolder, "menu_panel.cpp GamesClick: PsxrWindow AddGameFolder"},
    {Id::BrowseShader, "menu_panel.cpp Click: the file browser (.slangp, .slang)"},
    {Id::ImportLosslessDll, "menu_panel.cpp Click: the file browser (Lossless.dll)"},
    {Id::ModsSegment, "menu_mods.cpp ModsClick"},
    {Id::DownloadCheats, "menu_mods.cpp ModsClick"},
    {Id::AddCheat, "menu_mods.cpp ModsClick"},
    {Id::InstallCheatFile, "menu_mods.cpp ModsClick"},
    {Id::InstallFromZip, "menu_mods.cpp ModsClick"},
    {Id::ZipBack, "menu_mods.cpp ModsClick"},
    {Id::ZipChip, "menu_mods.cpp ModsClick"},
    {Id::ZipUp, "menu_mods.cpp ModsClick"},
    {Id::ZipEntry, "menu_mods.cpp ModsClick"},
    {Id::ZipChoice, "menu_mods.cpp ModsClick"},
    {Id::TexturePreload, "menu_mods.cpp ModsClick"},
    {Id::Cheat, "menu_mods.cpp ModsClick"},
    {Id::CheatGroup, "menu_mods.cpp ModsClick"},
    {Id::CheatsOtherVersion, "menu_mods.cpp ModsClick"},
    {Id::InstallMods, "menu_mods.cpp ModsClick"},
    {Id::ModsBack, "menu_mods.cpp ModsClick"},
    {Id::Mod, "menu_mods.cpp ModsClick"},
    {Id::ModRemove, "menu_mods.cpp ModsClick"},
    {Id::ModInstall, "menu_mods.cpp ModsClick"},
    {Id::ModCancel, "menu_mods.cpp ModsClick"},
    {Id::ModLink, "menu_mods.cpp ModsClick"},
    {Id::CustomTextures, "menu_mods.cpp ModsClick"},
    {Id::TexturePack, "menu_mods.cpp ModsClick"},
    {Id::RestartGame, "menu_mods.cpp ModsClick"},
    {Id::DownloadPacks, "menu_mods.cpp ModsClick"},
    {Id::TexturesBack, "menu_mods.cpp ModsClick"},
    {Id::PackDownload, "menu_mods.cpp ModsClick"},
    {Id::PackCancel, "menu_mods.cpp ModsClick"},
    {Id::PackLink, "menu_mods.cpp ModsClick"},
    {Id::PackDelete, "menu_mods.cpp ModsClick"},
    {Id::UpdateNote, "menu_mods.cpp ModsClick"},
    {Id::TurnBackOn, "menu_mods.cpp ModsClick"},
    {Id::ModNote, "the Mods tab's drawing: a tooltip's anchor, no action"},
    {Id::PackNote, "the Mods tab's drawing: a tooltip's anchor, no action"},
    {Id::ModVersion, "the Mods tab's drawing: a tooltip's anchor, no action"},
    {Id::ModCompat, "the Mods tab's drawing: a tooltip's anchor, no action"},
    {Id::PackCompat, "the Mods tab's drawing: a tooltip's anchor, no action"},
    // PSXR next-optimize: Optimize for Frame (PS2 only: PCSX2 reads the KTX copies), each run in xrmock
    // on Dragon Quest VIII with a 15 GB pack and its PNG version (beam and trigger, beam and A, B back)
    {Id::PackCustomize, "menu_mods.cpp ModsClick: the pack's page (OpenTextureParts)"},
    {Id::PartsAllOn, "mods_service.cpp AllParts"},
    {Id::PartsAllOff, "mods_service.cpp AllParts"},
    {Id::TexturePart, "mods_service.cpp PartClicked"},
    {Id::TextureLayer, "mods_service.cpp LayerChanged"},
    {Id::LayerUp, "mods_service.cpp LayerChanged"},
    {Id::LayerDown, "mods_service.cpp LayerChanged"},
    {Id::PartUp, "mods_service.cpp MovePart"},
    {Id::PartDown, "mods_service.cpp MovePart"},
    {Id::PartsBack, "menu_mods.cpp ModsClick, ModsBack: the page's back arrow, B"},
    {Id::OptimizePack, "menu_mods.cpp ModsClick: the estimate, its question, the converter (mods_service.cpp)"},
    {Id::OptimizeStop, "menu_mods.cpp ModsClick: the converter stops; Optimize again carries on"},
    {Id::UseOriginal, "menu_mods.cpp ModsClick: the PNG pack in use again"},
    {Id::OptimizeNudge, "menu_mods.cpp ModsClick: a PNG pack of 1 GB or more turned on: its page"},
    {Id::RemoveOriginal, "menu_mods.cpp ModsClick: its question, the original deleted"},
    {Id::HostItem, "menu_online.cpp Click: the Online tab's items"},
};

// Only a 3DS, DS, GBA or Game Boy game, Kid Icarus: Uprising, PokeDaisy, CTGP-7 or the Homebrew
// tab has these.
const std::vector<Id> kOtherConsoles = {
    // the 3DS's bottom screen, its touch, motion and renderer
    Id::HideBottomScreen, Id::TouchpadTouch, Id::MouseMode, Id::RecentreAtEdge, Id::CursorSpeed,
    Id::BottomScreenReticle, Id::ReticleAtEdge, Id::ReticleSpeed, Id::ReticleCenter,
    Id::ReticleStick, Id::ReticleEdgeCStick, Id::MotionControls, Id::AsyncShaders,
    Id::AccurateImageCopies,
    // Kid Icarus: Uprising (Angel's Aim)
    Id::GyroAim, Id::GyroSensitivity, Id::TurnZone, Id::TurnSpeed, Id::TurnSpeedVertical,
    Id::Recoil, Id::WeaponInHand, Id::LaserSight, Id::MuzzleFlash, Id::Projectiles,
    Id::ProjectileSize, Id::ProjectileSpeed, Id::RecoilCharged, Id::RecoilRapid, Id::WeaponSize,
    Id::WeaponScale, Id::CalibrateAim, Id::CalibrateAimReset, Id::AimingDivider,
    Id::AngelsAimLink, Id::AngelsAimReport, Id::AngelsAimSend, Id::KeepOnScreen,
    Id::GripFreesAim, Id::TurnZoneFrom, Id::WeaponOpacity, Id::ProjectileOpacity,
    Id::MuzzleFlashSize, Id::TriggerLayout, Id::KiuBottomScreen, Id::KiuBottomSize,
    Id::KiuOverShoulder, Id::KiuSnapTurn, Id::KiuBottomOpacity, Id::KiuBottomReset,
    Id::KiuReticleSize, Id::KiuMarkerSize, Id::KiuPitOpacity, Id::KiuWristAngle,
    Id::KiuWristAlong, Id::KiuCutscenes, Id::KiuHud, Id::KiuHudSize, Id::KiuHudOpacity,
    Id::KiuArm, Id::KiuHudLinked, Id::KiuHudAcross, Id::KiuHudHeight, Id::KiuBarAcross,
    Id::KiuBarHeight, Id::KiuScoreAcross, Id::KiuScoreHeight, Id::KiuSubtitleHeight,
    Id::KiuSubtitleSize, Id::KiuTalkPortraits, Id::KiuTalkPortraitsOpacity,
    Id::KiuPortraitsLinked, Id::KiuPortraitsAcross, Id::KiuPortraitsHeight, Id::KiuStickClick,
    Id::Kiu60Fps, Id::KiuHideOffHand, Id::KiuPowerMenu, Id::KiuPowerMenuAcross,
    Id::KiuPowerMenuHeight, Id::KiuPowerMenuOpacity, Id::KiuBottomHudHeader,
    Id::KiuBottomHudHearts, Id::KiuBottomHudItems, Id::KiuBottomHudPopup, Id::AngelsAimGroup,
    // PokeDaisy
    Id::Pd3dsCamera, Id::Pd3dsZoom, Id::Pd3dsCompanion, Id::Pd3dsCompanionLocation,
    Id::PdCompanionFlat, Id::PokeHudUpscaling, Id::PokeDaisyHeader, Id::RotatePages,
    Id::TurnPage, Id::MapRefresh, Id::AutoRun, Id::RunIndoors, Id::WildEncounters,
    Id::ReusableTms, Id::InstantText, Id::TradeEvolutions, Id::PokeHud, Id::PokeDarkMode,
    Id::BattleInfo, Id::BattleHints, Id::OneTapMoves, Id::BattleStyle, Id::QuickMenuStyle,
    // DS, GBA and Game Boy games
    Id::CoreHeader, Id::GbaSolarLevel, Id::DsConsoleMode, Id::DsTouchEnabled, Id::DsMicBlow,
    Id::DsLidToggle, Id::DsScreenRotation, Id::DsPrimaryScreen, Id::ImportSave,
    Id::SecondScreen, Id::AllowGameEditing, Id::GbaDsHeader, Id::Ds3dDepth, Id::DepthOn,
    Id::DepthFollows, Id::ColorCorrection, Id::GbPalette, Id::GbaMapSplit,
    // the Homebrew tab and CTGP-7 (3DS)
    Id::HomebrewInstall, Id::HomebrewUpdate, Id::HomebrewPlay, Id::HomebrewReinstall,
    Id::HomebrewCheck, Id::HomebrewUninstall, Id::HomebrewDialogCheck,
    Id::HomebrewDialogConfirm, Id::HomebrewDialogCancel, Id::Ctgp7Install, Id::Ctgp7Launch,
    Id::Ctgp7Cancel, Id::Ctgp7Website, Id::Ctgp7Uninstall,
};

bool HostRow(Id id, const Menu::CoreCaps& caps) {
    if (id == Id::GameOptions) { // PSXR covers: a tile's three dots (menu_panel.cpp GamesAction)
        return true;
    }
    if (id == Id::GamesSearch) { // PSXR next-files: the game keyboard over the menu
        return true;
    }
    // PSXR next-files: Custom Shader's file and Import Lossless.dll: the mods service's browser
    // (the shared rows show them under Shader on Custom and Frame Generation on)
    if (id == Id::BrowseShader || id == Id::ImportLosslessDll) {
        return true;
    }
    // PSXR next-files: Add Cheat (the game keyboard), Install Cheat File and Install from Zip (the
    // mods service's browser) for every console's cheats and packs (vr_shared 0020)
    if (id == Id::AddCheat || id == Id::InstallCheatFile || id == Id::InstallFromZip) {
        return true;
    }
    // PSXR next-files: Add Folder and a tile's Use My Own Image open Qt's dialog in PSXR's Window,
    // as Azahar's in its window; without one (Android) they're left out (vr_shared 0010)
    if (id == Id::GamesAddFolder || id == Id::GameOption) {
        return g_has_window.load();
    }
    return RowShown(caps, id);
}


// A PSXR lock (UI::Lock) the menu shows with PSXR's own reason (menu_host.cpp MenuLock).
std::string HostLockText(uint8_t lock) {
    return UI::ExplainLock(static_cast<UI::Lock>(lock - Menu::kHostLock));
}

// Where Azahar's tooltip names what PSXR hasn't (a Primary Screen, Wide and Full immersive
// modes), PSXR's own (its settings table's).
std::string HostExplain(Id id, const Menu::CoreCaps&) {
    switch (id) {
    case Id::HostConsoleButton: // draft
        return "Presses the controller's Analog button.";
    case Id::HostGameType: // draft
        return UI::GetSettingRow(SettingId::GameType).tooltip;
    case Id::ImmersiveMode:
        return UI::GetSettingRow(SettingId::ImmersiveMode).tooltip;
    case Id::ScreenCurve:
        return UI::GetSettingRow(SettingId::ScreenCurve).tooltip;
    case Id::ScreenShape:
        return UI::GetSettingRow(SettingId::AspectRatio).tooltip;
    case Id::PrimaryScreenSize:
        return UI::GetSettingRow(SettingId::Size).tooltip;
    case Id::InternalResolution: // Azahar's for the 3DS (its GBA one says "Higher is sharper.")
        return UI::GetSettingRow(SettingId::InternalResolutionPs2).tooltip;
    case Id::TextureFilter:
        return UI::GetSettingRow(SettingId::TextureFilterPs2).tooltip;
    case Id::FastForwardSpeed: // Azahar's picks "Menu + Right Trigger" off its own controls; PSXR's
        return UI::GetSettingRow(SettingId::FastForwardSpeed).tooltip; // chord is View + Right Trigger
    case Id::MotionClarityNormal: // PSXR next-picture, draft: Azahar's names its Off and Wide modes
        return UI::GetSettingRow(SettingId::MotionClarityNormal).tooltip; // and the Primary screen
    case Id::WorldScale: // PSXR next-scale: Azahar's for the Frame's controls; its other one says
        // Move Screens, which PSXR hasn't, and the Quest's grips are the game's L2 and R2 (draft)
        return FrameXr::Input::PcControlsInUse(0) ? "How big the game world feels." : std::string{};
    case Id::CameraPullback: // PSXR n-immersive, drafts: Azahar's name its Full modes
        return UI::GetSettingRow(SettingId::CameraPullback).tooltip;
    case Id::ScaleX: // Azahar's goes on about Stretch, which PSXR hasn't: its first sentence
        return UI::GetSettingRow(SettingId::ImmersiveScaleX).tooltip;
    case Id::HudSpacingX:
        return UI::GetSettingRow(SettingId::HudSpacingX).tooltip;
    case Id::HudSpacingY:
        return UI::GetSettingRow(SettingId::HudSpacingY).tooltip;
    default:
        return {};
    }
}

// A choice's tooltip where PSXR's settings table has its own (Super Resolution's SGSR 2 says
// PlayStation games where Azahar's says 3DS games).
std::string HostExplainOption(Id id, int index, const Menu::CoreCaps& caps) {
    const RowEntry* row = FindRow(id);
    if (!row || row->setting == SettingId::None || index < 0) {
        return {};
    }
    const auto& options =
        UI::GetSettingRow(SettingOf(*row, UI::ConsoleFromName(ConsoleName(caps)))).options;
    return index < static_cast<int>(options.size())
               ? options[static_cast<std::size_t>(index)].tooltip
               : std::string{};
}

// Immersive Mode is Off or On in PSXR (owner, PLAN-2): no other console's game names.
std::vector<std::string> HostImmersiveChoices(const Menu::CoreCaps&) {
    std::vector<std::string> out;
    for (const UI::SettingOption& o : UI::GetSettingRow(SettingId::ImmersiveMode).options) {
        out.push_back(o.label);
    }
    return out;
}

// The console's shaders (post_shaders.cpp ShadersFor), Azahar's values; Custom needs Azahar's
// file browser, which PSXR's menu hasn't, so it stays on the Qt page.
std::vector<int> HostShaders(const Menu::CoreCaps& caps) {
    std::vector<int> out;
    // PSXR next-files: Custom too (its file from Install from Zip's browser, BrowseShader)
    for (const Post::PostShaderId id : Post::ShadersFor(ConsoleName(caps))) {
        out.push_back(static_cast<int>(id));
    }
    return out;
}

// The console's own texture filters.
std::vector<std::string> HostTextureFilters(const Menu::CoreCaps& caps) {
    std::vector<std::string> out;
    const SettingId id = UI::TextureFilterRow(UI::ConsoleFromName(ConsoleName(caps)));
    for (const UI::SettingOption& o :
         UI::GetSettingRow(id == SettingId::None ? SettingId::TextureFilterPs2 : id).options) {
        out.push_back(o.label);
    }
    return out;
}

// Edge Fill without Azahar's Overscan (settings_keys.h): vr_shared 0130.
std::vector<std::string> HostEdgeFills(const Menu::CoreCaps&) {
    std::vector<std::string> out;
    for (const UI::SettingOption& o : UI::GetSettingRow(SettingId::EdgeFill).options) {
        out.push_back(o.label);
    }
    return out;
}

// Aspect Ratio: a PlayStation game is 4:3 or 16:9 (Azahar's list starts with the 3DS's shape).
std::vector<std::string> HostScreenShapes(const Menu::CoreCaps&) {
    std::vector<std::string> out;
    for (const UI::SettingOption& o : UI::GetSettingRow(SettingId::AspectRatio).options) {
        out.push_back(o.label);
    }
    return out;
}

// The Graphics section's pages (vr_shared 0180, notes/handoff/graphics-pages.md): what stays in the
// list is what a game is set up with, the rest is behind More 3D Settings, Picture and Performance.
// Each row keeps its setting, lock and tooltip; only its place is another. A row not named here stays
// in the list, so a new one always shows.
Id HostBehind(Id id, const Menu::CoreCaps&) {
    switch (id) {
    // More 3D Settings: a 3D game's, then a 2D game's layers'
    case Id::HostGameType:
    case Id::HoloWindow:
    case Id::HudDepth:
    case Id::Convergence:
    case Id::EyeTrackedConvergence:
    case Id::EyeConvergenceSpeed:
    case Id::CameraZoom:
    case Id::DominantEye:
    case Id::DioramaVolume:
    case Id::DioramaShadows:
    case Id::DioramaAutoDepth:
    case Id::InvertDepth:
    case Id::DepthEdges:
        return Id::More3dSettings;
    case Id::TextureFilter:
    case Id::SuperResolution:
    case Id::SuperResolutionSharpness:
        return Id::PictureSettings;
    case Id::DynamicResolution:
    case Id::RefreshRate:
    case Id::OptimizePreset:
    case Id::FrameGen:
    case Id::ImportLosslessDll:
    case Id::FrameGenFlow:
    case Id::FoveatedRendering:
    case Id::FoveationInnerRadius:
    case Id::FoveationMiddleRadius:
    case Id::FoveationMiddleRate:
    case Id::FoveationOuterRate:
    case Id::MotionClarityNormal:
        return Id::PerformanceSettings;
    default:
        return Id::None;
    }
}

bool HostTab(Menu::Tab tab, const Menu::CoreCaps& caps) {
    return TabShownByHost(caps, tab);
}

} // namespace

const std::vector<RowEntry>& Rows() {
    return kRows;
}

const RowEntry* FindRow(Menu::Id id) {
    const auto it = std::find_if(kRows.begin(), kRows.end(),
                                 [id](const RowEntry& r) { return r.id == id; });
    return it == kRows.end() ? nullptr : &*it;
}

UI::SettingId SettingOf(const RowEntry& row, UI::Console console, bool immersive) {
    if (row.id == Id::Depth3d && immersive) {
        return SettingId::ImmersiveDepth;
    }
    if (row.id == Id::InternalResolution) {
        const SettingId own = UI::InternalResolutionRow(console);
        return own == SettingId::None ? SettingId::InternalResolutionPs2 : own;
    }
    if (row.id == Id::TextureFilter) {
        const SettingId own = UI::TextureFilterRow(console);
        return own == SettingId::None ? SettingId::TextureFilterPs2 : own;
    }
    return row.setting;
}

void SetConsoleButton(const char* name) {
    g_console_button.store(name ? name : "");
}

void SetHasWindow(bool window) {
    g_has_window.store(window);
}

bool HasWindow() {
    return g_has_window.load();
}

const std::vector<LeftOut>& LeftOutRows() {
    return kLeftOut;
}

const std::vector<OtherPlace>& OtherPlaces() {
    return kOtherPlaces;
}

const std::vector<Id>& OtherConsoles() {
    return kOtherConsoles;
}

void InstallHostRules() {
    Menu::HostRules rules;
    rules.row = &HostRow;
    rules.tab = &HostTab;
    rules.lock_text = &HostLockText;
    rules.explain = &HostExplain;
    rules.explain_option = &HostExplainOption;
    rules.immersive_choices = &HostImmersiveChoices;
    rules.shaders = &HostShaders;
    rules.texture_filters = &HostTextureFilters;
    rules.screen_shapes = &HostScreenShapes;
    rules.edge_fills = &HostEdgeFills;
    rules.behind = &HostBehind;
    rules.custom_shader_in_layers = true; // vr/diorama/layer_shader.cpp (vr_shared 0131)
    // Dynamic Resolution's floor is the Internal Resolution setting, its ceiling Immersive's two
    // steps over it: at 1x it still has steps (owner, PLAN-2).
    rules.own_dynamic_resolution_lock = true;
    rules.console_button = [] { return std::string{g_console_button.load()}; };
    // PSXR next-scale: Immersive Mode On is PSXR's Full mode (the camera follows the head), so
    // World Scale unlocks with it (vr_shared 0030); Off has PSXR's own lock (menu_settings.cpp).
    rules.full_mode_from = 1;
    Menu::SetHostRules(rules);
}

void ShowRow(Menu::CoreCaps& caps, Menu::Id id, bool shown) {
    const auto i = static_cast<std::size_t>(id);
    const uint64_t bit = uint64_t{1} << (i % 64);
    caps.host_rows[i / 64] = shown ? caps.host_rows[i / 64] | bit : caps.host_rows[i / 64] & ~bit;
}

void ShowTab(Menu::CoreCaps& caps, Menu::Tab tab, bool shown) {
    const uint32_t bit = 1u << static_cast<uint32_t>(tab);
    caps.host_tabs = shown ? caps.host_tabs | bit : caps.host_tabs & ~bit;
}

bool RowShown(const Menu::CoreCaps& caps, Menu::Id id) {
    const auto i = static_cast<std::size_t>(id);
    return i < caps.host_rows.size() * 64 && (caps.host_rows[i / 64] >> (i % 64)) & 1u;
}

bool TabShownByHost(const Menu::CoreCaps& caps, Menu::Tab tab) {
    return (caps.host_tabs >> static_cast<uint32_t>(tab)) & 1u;
}

} // namespace PSXR::VR::SharedMenu
