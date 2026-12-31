// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next: the adapter between Azahar VR's shared menu and PSXR. It fills Azahar's MenuModel
// from PSXR's settings store, the running game and its saves (Azahar's MenuPanel::BuildModel
// does this for Azahar), and turns a row's new value into PSXR's setting (Azahar's SetSetting
// and UseGlobal). The rows it fills are menu_rows.h's, no others.

#pragma once

#include <array>
#include <string>
#include <vector>

#include "frame_xr/menu/tab_menu.h"
#include "vr/input/gamepads.h"
#include "vr/menu/menu_settings.h"
#include "vr/settings_store.h"
#include "vr/stereo/three_d_caps.h"

namespace PSXR::VR::SharedMenu {

namespace Menu = FrameXr::Menu;

constexpr int kSlots = 10; ///< Save State and Load State: two columns of five (Azahar's)

/// What the shell does for a click (Azahar's MenuRequest, for PSXR's actions).
enum class Action {
    Continue,     ///< the menu closes
    QuickSave,
    QuickLoad,
    SaveSlot,     ///< index: 1 to kSlots
    LoadSlot,     ///< index: 1 to kSlots
    Restart,
    Screenshot,
    CloseGame,
    SwitchToFlat,
    ResetPosition, ///< the Position tab's Reset Position: the screen back in front of the head
    ConsoleButton, ///< Settings, Console: the console's own button (PS2: Analog)
    Window,       ///< PSXR display: PSXR's Window (Azahar's window in the in-game menu)
    About,        ///< PSXR next-picture: PSXR's Window with pcsx2-qt's About open (Azahar's About)
    MoreSettings, ///< PSXR's Window with pcsx2-qt's Settings open (Azahar's MoreSettings)
    PlayGame,     ///< path
    SettingChanged, ///< setting: already in the store; index 1: the game's own value
    // PSXR covers: a tile's Options and Settings' Download Thumbnails (Azahar's FavouriteGame,
    // GameCover and DownloadThumbnails requests)
    FavouriteGame,      ///< path
    GameCover,          ///< path; index: Covers::CoverAction (Box, Title, Snap, None, Own, Reset)
    DownloadThumbnails, ///< path: the games the Games tab shows, one per line
    NoticeAnswer,       ///< the question over the menu (HostState::notice): index 1 yes, 0 no, 2 extra
    // PSXR next-controls: Azahar's autosave requests (MenuCommand::LoadAutosave, UndoLoad)
    LoadAutosave, ///< path: the card's AutosaveCard::id (Autosave::EntryId)
    UndoLoad,
    // PSXR next-files: Azahar's AddGameFolder (Qt's folder dialog in PSXR's Window)
    AddGameFolder,
    FillView, ///< Settings, Immersive: the immersive screen's size and Horizontal Scale, once
    Optimize, ///< Settings, Graphics: measures the game, then sets both resolution rows
};

struct Event {
    Action action = Action::Continue;
    int index = 0;
    std::string path;
    UI::SettingId setting = UI::SettingId::None;
};

/// What the shell knows of the running game when the menu shows.
struct HostState {
    std::string game;  ///< the per-game key (serial or file name); "" no game runs
    std::string title;
    UI::Console console = UI::Console::None;
    UI::Profile profile = UI::Profile::Frame;
    bool can_flat = false;       ///< Switch to Flat has a host (the desktop)
    bool can_window = false;     ///< PSXR display: PSXR's Window has a Qt window (the desktop)
    bool passthrough_ok = false;
    bool gaze_available = false; ///< the runtime offers eye tracking (EyeConvergence::Offered)
    bool cpu_narrowed = false; ///< PSXR next-picture: common/cpu_affinity.h Narrowed()
    /// PSXR next-picture: the display's rate when it is not a whole number of refreshes a 60 fps
    /// picture (MotionClarity::UnevenHz), else 0: Black Frame Insertion's "Needs 120 Hz" note.
    int bfi_uneven_hz = 0;
    ThreeDCaps three_d;          ///< the running core's 3D
    bool quick_save = false;     ///< the game's quick save is there
    std::array<std::string, kSlots> slots; ///< each slot's time ("" empty)
    /// PSXR next-controls: Load State's Autosave card, newest first (vr_shell.cpp Autosaves), and
    /// Undo Load's snackbar text ("" none): Azahar's SetInGameMenuAutosaves.
    std::vector<Menu::AutosaveCard> autosaves;
    std::string undo_load;
    Menu::GamesList games;
    std::string running;         ///< the running game's path in `games`
    Menu::ModsDialog notice;     ///< PSXR covers: a question over the menu (Azahar's SetInGameMenuNotice)
    // What the device and the running core can do (UI::SettingState's, for PSXR's locks).
    bool can_curve = true;       ///< the runtime has cylinder layers (Screen Curve)
    bool can_foveate = false;    ///< variable-rate shading (foveation_state.h)
    bool layers_ok = false;      ///< a 2D game's layers (diorama/core_layers_state.h Is2D)
    bool game_3d = false;        ///< the core says the game is 3D (Has3D)
    bool lossless_dll = false;   ///< Frame Generation's Lossless.dll is there
    unsigned refresh_rates = 0;  ///< RefreshRate::g_offered (bit i: kHz[i])
    bool android = false;        ///< Quest / XR Elite: Immersive takes no extra resolution steps
    bool pad_mode_locked = false; ///< CoreControl::PadModeLocked: Analog locked
    /// The gamepads that count, for Edit Controls (vr/input/gamepads.h Connected).
    std::vector<Input::GamepadState> gamepads;
    bool hardcore = false;       ///< RetroAchievements' Hardcore Mode is on for this game
    int frame_gen_state = 0;     ///< Azahar's FrameGenState (Frame Generation's note)
    /// The Stats tab's rows, Azahar's stats_rows.h groups (FillStats).
    std::vector<std::vector<std::pair<std::string, std::string>>> stats;
};

/// Azahar's MenuPanel::BuildModel for PSXR: the rows of menu_rows.h, the scope (0 Global,
/// 1 Per-Game), the saves and the games; which rows and tabs show (Capabilities::host_rows).
void BuildModel(const SettingsStore& store, const HostState& host, int scope,
                Menu::MenuModel* model);

/// Azahar's MenuPanel::SetSetting for PSXR: `value` is the row's (a choice's index, a switch's
/// 0 or 1, a slider's value); written for the scope. Adds SettingChanged.
void SetSetting(SettingsStore& store, const HostState& host, int scope, Menu::Id id, int value,
                std::vector<Event>* events);

/// The row's value now in the scope (a switch's 0 or 1): Click toggles a switch from it.
int CurrentValue(const SettingsStore& store, const HostState& host, int scope, Menu::Id id);

/// Azahar's MenuPanel::UseGlobal: the row's setting follows the global value again.
/// PSXR next-files: Install from Zip's Custom Shader: `path` as the shader file and Shader on
/// Custom, for `game` when `per_game` (Azahar's ZipShader). Any thread (the mods service's).
void PickCustomShader(SettingsStore& store, const std::string& path, bool per_game,
                      const std::string& game);
void UseGlobal(SettingsStore& store, const HostState& host, Menu::Id id,
               std::vector<Event>* events);

/// The shared menu's CoreKind of a PSXR console.
Menu::CoreCaps CapsFor(UI::Console console);

} // namespace PSXR::VR::SharedMenu
