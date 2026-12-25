// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Boto VR's one settings table (Source/Core/VideoCommon/VR/FrameUI/MenuSettings.*, 51cf92b46c)
// rewritten over PSXR's settings store; row names, choices and tooltips are Azahar VR's
// (src/frame_xr/menu/tab_menu.cpp, sr-fix 4d7449145) where the feature is the same.

// The settings in the VR menu as data: which rows there are, on which tab and section, what they
// say, what they store and where. The VR menu builds its rows from this table and the Qt pages are
// meant to be generated from the same rows (key, label, choices, tooltip, default, scope, console
// filter), so names, order, choices and tooltips never drift. No OpenXR, no Qt, no drawing here.
//
// Values live in the settings store (vr/settings_store.h) under the row's key. A row that may have
// a value of its own for one game keeps it under PerGameKey(key, game); the global value is used
// while the game has none.

#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "vr/settings_store.h"
#include "vr/stereo/three_d_caps.h"

namespace PSXR::VR::UI {

enum class SettingId : int {
    None = -1,
    // Position
    Distance,
    Size,
    ScreenCurve,
    AspectRatio,
    // Controls (Buttons)
    FaceButtons,
    Shoulders,
    LeftStick,
    // Settings: General
    MenuPausesGame,
    DownloadGameCovers, ///< PSXR covers (vr/covers)
    // Settings: Graphics
    ImmersiveMode, ///< PSXR host3d (was Display: Stereo Screen / Immersive): Settings, Immersive
    Background,
    KeyColor,
    // Edit Controls
    ShareButtons,
    GameType,         ///< PS1: Auto, 2D or 3D, over the layers' rows or the 3D ones
    ThreeDHeader,     ///< PSXR host3d: "Stereoscopic 3D", heading the 3D rows
    ThreeDDepth,      ///< first, as Azahar's; 0 is Off (plain 2D)
    ThreeDConversion, ///< was vr-stereo's Geometry 3D switch
    Convergence,
    EyeTrackedConvergence, ///< Azahar VR's, only where the runtime has eye tracking
    EyeConvergenceSpeed,
    HudDepth,
    DominantEye,
    ThreeDFov,
    WindowParallax,
    // PSXR diorama: Settings, Graphics, under the Stereoscopic 3D rows (2D games; Azahar VR's rows)
    LayerSeparation,
    StereoStyle,
    LayerDominantEye, ///< Dominant Eye under 3D Style Stereo Screen: host3d's key, shown in its place
    LayerThickness,
    DioramaShadows,
    AutoDepth,
    InvertDepth,
    EdgeFill,
    // PSXR foveation: Settings, Graphics, before Shader (vr/foveation/foveation_rows.h)
    FoveatedRendering,
    FoveationInnerRing,
    FoveationMiddleRing,
    FoveationMiddleRate,
    FoveationOuterRate,
    // PSXR shaders: Settings, Graphics, the Picture block (Azahar VR's rows, vr/post)
    Shader,
    CustomShader, ///< a file name in the store, a number on the row (vr/post/shader_files.h)
    ShaderStrength,
    CrtCurvature,
    DioramaShader, ///< PSXR diorama: the Shader on the Diorama's layers
    // PSXR super resolution: Settings, Display, the Picture block before Shader (Azahar's rows)
    SuperResolution,
    SuperResolutionSharpness,
    // PSXR frame gen: Settings, Display, after Sharpness (Azahar's rows and order)
    FrameGen,
    ImportLosslessDll, ///< an action: no key, nothing stored (vr/framegen/dll_files.h)
    FrameGenFlow,
    // PSXR menu-fix: Azahar VR's rows (tab_menu.cpp, origin/steam-frame): Settings, General
    WindowScale,
    FastForwardSpeed,
    FastForwardAudio,
    // Settings, Graphics: right under the 3D block, as under Azahar's 3D Depth. Internal
    // Resolution is one row per console (its own key and steps); one shows, the running game's.
    InternalResolutionPs1,
    InternalResolutionPs2,
    InternalResolutionPsp,
    TextureFilterPs1, ///< one row per console too
    TextureFilterPs2,
    TextureFilterPsp,
    DynamicResolution,
    RefreshRate,
    // Controls, Buttons (Azahar's: under Face Buttons)
    ShowControllers,
    ControllersInFront,
    // The Stats tab
    ShowStats,
    StatsPosition,
    WristSide,
    // PSXR desktop: the Qt VR page's own rows (MenuSection::Desktop), never on the VR menu
    Flat,
    Flat3D,
    FlatSwapEyes,
    // PSXR next-controls: Azahar VR's Saves rows (Settings, General; per game)
    Autosave,
    AutosaveEvery,
    AutosaveKeep,
    // PSXR next-picture: Azahar VR's Use All CPU Cores (Settings, General; global)
    UseAllCpuCores,
    // PSXR next-picture: Azahar VR's Black Frame Insertion (Settings, Graphics, last; per game)
    MotionClarityNormal,
    // PSXR next-scale: Azahar VR's World Scale (Settings, Immersive, under Immersive Mode; per game)
    WorldScale,
    // PSXR n-immersive: Azahar VR's Camera Pullback and HUD Spacing (Settings, Immersive; per game)
    CameraPullback,
    HudSpacingX,
    HudSpacingY,
    // Azahar VR's Horizontal and Vertical Scale (Settings, Immersive; per game)
    ImmersiveScaleX,
    ImmersiveScaleY,
    /// Azahar VR's Immersive 3D Depth: on the VR menu it is the 3D Depth row while Immersive runs
    ImmersiveDepth,
    Count,
};

constexpr std::size_t NUM_SETTINGS = static_cast<std::size_t>(SettingId::Count);

/// The menu's tabs, in Azahar VR's order (those PSXR has: Azahar's rail is Main, Games, Position,
/// Controls, Mods, Homebrew, Stats, Settings). Mods goes in before Stats.
enum class MenuTab { Main, Games, Position, Controls, Stats, Settings };

/// A list of rows: the Position tab's, the Controls tab's Buttons page, a section of Settings, or
/// Edit Controls' own (on its page, not in a list). Desktop: pcsx2-qt's VR page only (Flat, Flat 3D,
/// Swap Eyes), on no tab of the VR menu.
enum class MenuSection { Screen, Buttons, General, Display, Immersive, EditControls, Desktop, Stats,
                         Count };

constexpr std::size_t NUM_SECTIONS = static_cast<std::size_t>(MenuSection::Count);

MenuTab TabOf(MenuSection section);
/// The sections of a tab, in order (one for Position and Controls).
std::vector<MenuSection> SectionsOf(MenuTab tab);
/// What a section is called on its tab's segmented button ("General", "Graphics").
const char* SectionName(MenuSection section);

enum class RowKind { Header, Switch, Segmented, Dropdown, Slider };

/// Global: one value for every game. PerGame: the global value, or the game's own.
enum class Scope { Global, PerGame };

/// Consoles a row is shown for (bits).
namespace Consoles {
constexpr uint8_t PS1 = 1, PS2 = 2, PSP = 4, All = PS1 | PS2 | PSP;
} // namespace Consoles
enum class Console { None, PS1, PS2, PSP };
uint8_t ConsoleBit(Console console);
/// "PS1", "PS2", "PSP" (CoreControl::Console()); anything else is None.
Console ConsoleFromName(const std::string& name);

/// The controllers a row is shown for (bits): the Steam Frame's, or Quest / XR Elite's.
namespace Profiles {
constexpr uint8_t Frame = 1, Quest = 2, All = Frame | Quest;
} // namespace Profiles
enum class Profile { Frame, Quest };

/// How a row's value is kept in the store. Name: a word per choice (SettingRow::names), the
/// option's value its index (Fast Forward Audio's "normal_pitch", as vr/audio reads it).
enum class Stored { Bool, Int, Double, Name };

enum class Applies { Now, NextGame };

struct SettingOption {
    std::string label;
    double value = 0.0;
    std::string tooltip; ///< Azahar's ExplainOption; empty: the row's
};

struct SettingState;

struct SettingRow {
    SettingId id = SettingId::None;
    std::string key; ///< in the settings store ("VR/screen_distance")
    MenuSection section = MenuSection::General;
    RowKind kind = RowKind::Switch;
    std::string label;
    std::string tooltip; ///< one sentence (app-ui-rules)
    Stored stored = Stored::Bool;
    double default_value = 0.0;
    Scope scope = Scope::Global;
    uint8_t consoles = Consoles::All;
    uint8_t profiles = Profiles::All;
    Applies applies = Applies::Now;
    /// Segmented, Dropdown, and a Slider that stops only at these.
    std::vector<SettingOption> options;
    /// Stored::Name: the word stored for each option value (0, 1, 2...).
    std::vector<std::string> names;
    /// Slider.
    double minimum = 0.0;
    double maximum = 1.0;
    double step = 1.0;
    std::string unit; ///< after the number: " m", "°"
    std::string zero_label; ///< PSXR host3d: shown for the slider's minimum ("Off")
    int decimals = 0;
    /// Shown only while this setting has this value (Key Colour under Chroma Key).
    SettingId shown_with = SettingId::None;
    double shown_value = 0.0;
    /// PSXR diorama: shown while `shown_with` does NOT have `shown_value` (Azahar's rows under
    /// Layer Separation, shown while it is above 0).
    bool shown_unless = false;
    /// PSXR diorama: and while this one has this value (Layer Thickness under 3D Style: Diorama).
    SettingId also_shown_with = SettingId::None;
    double also_shown_value = 0.0;
    /// PSXR shaders: shown only while this says so (Shader Strength while a curated shader is on).
    bool (*shown_if)(const SettingState& state) = nullptr;
};

/// Every row, in menu order.
const std::vector<SettingRow>& GetSettingRows();
const SettingRow& GetSettingRow(SettingId id);
const SettingRow* FindSettingRow(const std::string& key);

/// Every setting as a number: a switch is 0 or 1, a choice its option's value.
using SettingNumbers = std::array<double, NUM_SETTINGS>;

struct SettingValues {
    SettingNumbers global{};
    SettingNumbers game{};             ///< what the running game uses (its own or the global)
    std::bitset<NUM_SETTINGS> own;     ///< the game has a value of its own
    bool operator==(const SettingValues&) const = default;
};

/// What the rows depend on besides the values.
struct SettingState {
    SettingValues values;
    Scope scope = Scope::Global; ///< the tab's Global / Per-Game switch
    bool has_game = false;
    Console console = Console::None;
    Profile profile = Profile::Frame;
    bool passthrough_ok = false; ///< the runtime offers passthrough
    bool gaze_available = false; ///< the runtime offers eye tracking
    bool can_curve = true;       ///< the runtime has cylinder layers
    bool immersive_ok = false;   ///< the core has Immersive (none yet)
    ThreeDCaps three_d;          ///< host3d: what the running core can do in 3D
    /// PSXR diorama: the core hands over a 2D game's layers (`<prefix>_has_3d` false and
    /// psxr_layers there); `game_3d`: the core says the game is 3D.
    bool layers_ok = false;
    bool game_3d = false;
    bool lossless_dll = false;   ///< PSXR frame gen: the player's Lossless.dll was found
    /// PSXR foveation: the device has variable-rate shading (vr/foveation/foveation_state.h).
    bool can_foveate = false;
    /// PSXR menu-fix: the refresh rates the runtime offers (bit i: kRefreshRates[i]); Refresh Rate
    /// shows with two or more, as Azahar's (RefreshRate::Shown).
    unsigned refresh_rates = 0;
    /// The display's rate when Black Frame Insertion can't flash at it (MotionClarity::UnevenHz),
    /// else 0 (no headset session too).
    int bfi_uneven_hz = 0;
    /// PSXR next-picture: the session gave fewer CPUs than are online (Use All CPU Cores shows).
    bool cpu_narrowed = false;

    /// The value shown: the game's in Per-Game, else the global one.
    double Get(SettingId id) const;
    bool IsOn(SettingId id) const {
        return Get(id) != 0.0;
    }
    /// What is shown until the store has it.
    void Set(SettingId id, double value);
    bool operator==(const SettingState&) const = default;
};

/// Why a row can't be changed.
enum class Lock { None, GlobalOnly, NoGame, CannotCurve, NoImmersive, No3D, Not3DMode, NoLayers,
                  Game3D, NoScreen, NoLosslessDll, CannotFoveate, AtLowest, PadModeLocked,
                  ImmersiveOff, NoWorldScale, NoHudSpacing, NoWindowSize, ConversionOff,
                  // Black Frame Insertion
                  DioramaOn, FrameGenOn, NotAt120Hz, No120Hz,
                  Hardcore }; ///< RetroAchievements' Hardcore Mode

/// Refresh Rate's choices (Azahar's RefreshRate::kHz).
inline constexpr std::array<int, 3> kRefreshRates{72, 90, 120};
/// The Internal Resolution row of a console (none for Console::None).
SettingId InternalResolutionRow(Console console);
/// The Texture Filter row of a console (none for Console::None).
SettingId TextureFilterRow(Console console);

/// Whether the row is on the menu at all (console, controllers, shown_with).
bool IsShown(const SettingRow& row, const SettingState& state);
/// The rows of a section that are shown.
std::vector<const SettingRow*> GetRows(MenuSection section, const SettingState& state);
Lock GetLock(const SettingRow& row, const SettingState& state);
std::string ExplainLock(Lock lock);

/// The options there are to choose from now (Passthrough only where the runtime has it).
std::vector<SettingOption> GetOptions(const SettingRow& row, const SettingState& state);
/// The option for a value, or -1.
int FindOption(const std::vector<SettingOption>& options, double value);
/// 0..1 along a slider, and back (at the slider's steps or stops).
float SliderFraction(const SettingRow& row, double value);
double SliderValue(const SettingRow& row, float t);
std::string FormatValue(const SettingRow& row, double value);

/// How many rows of a section have a value of the game's own, and the scope's tooltip for it.
int CountOwnValues(MenuSection section, const SettingState& state);
std::string DescribeOwnValues(int count);

// ---- The store ----

/// The key of a game's own value: vr/settings_store.h's PerGameKey, the one helper.
using VR::PerGameKey;
/// Gives the store every row's default.
void SetDefaults(SettingsStore& store);
/// The values of every row, the game's own ones too (`game` empty: none).
SettingValues ReadSettings(const SettingsStore& store, const std::string& game);
/// Writes a value: the global one, or the game's own in Per-Game (where the row allows it).
void WriteSetting(SettingsStore& store, SettingId id, double value, Scope scope,
                  const std::string& game);
/// The game's own values of a section go (Use Global Values for All).
void UseGlobalValues(SettingsStore& store, MenuSection section, const std::string& game);

} // namespace PSXR::VR::UI
