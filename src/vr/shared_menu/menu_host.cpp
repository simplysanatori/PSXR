// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_host.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>

#include "frame_xr/immersive_names.h" // PSXR next-scale: World Scale's stops
#include "vr/controls/controls_page.h"
#include "vr/log.h"
#include "vr/menu/menu_settings_3d.h"
#include "vr/post/post_shaders.h"
#include "vr/post/shader_files.h"
#include "vr/refresh_rate.h"
#include "vr/settings_keys.h"
#include "vr/shared_menu/menu_rows.h"
#include "vr/shell/autosave.h"
#include "vr/stereo/immersive_window.h"

namespace PSXR::VR::SharedMenu {

namespace {

using Menu::Id;
using UI::SettingId;

UI::SettingState StateFor(const SettingsStore& store, const HostState& host, int scope) {
    UI::SettingState s;
    s.values = UI::ReadSettings(store, host.game);
    s.has_game = !host.game.empty();
    s.scope = scope == 1 && s.has_game ? UI::Scope::PerGame : UI::Scope::Global;
    s.console = host.console;
    s.profile = host.profile;
    s.passthrough_ok = host.passthrough_ok;
    s.gaze_available = host.gaze_available;
    s.cpu_narrowed = host.cpu_narrowed; // PSXR next-picture
    s.three_d = host.three_d;
    s.immersive_ok = host.three_d.immersive_ok;
    s.can_curve = host.can_curve;
    s.can_foveate = host.can_foveate;
    s.layers_ok = host.layers_ok;
    s.game_3d = host.game_3d;
    s.lossless_dll = host.lossless_dll;
    s.refresh_rates = host.refresh_rates;
    s.bfi_uneven_hz = host.bfi_uneven_hz;
    return s;
}

/// The rules read the values of the scope the row writes: a Per-Game row in Per-Game the game's
/// (its 3D Conversion), a global row the global ones. As Azahar's, a global row shows in Per-Game
/// too and writes the global value (SetSetting): GlobalOnly is no lock here.
UI::SettingState ScopeFor(const UI::SettingState& s, const UI::SettingRow& row) {
    UI::SettingState in = s;
    if (row.scope == UI::Scope::Global) {
        in.scope = UI::Scope::Global;
    }
    return in;
}

/// A PSXR lock as Azahar's menu shows it: Azahar's own where it means the same, else a host lock
/// (core_rows.h kHostLock) that menu_rows.cpp explains with PSXR's words.
Menu::Lock MenuLock(UI::Lock lock) {
    switch (lock) {
    case UI::Lock::None:
    case UI::Lock::GlobalOnly:
        return Menu::Lock::None;
    case UI::Lock::NoGame:
        return Menu::Lock::NoGame;
    case UI::Lock::CannotCurve:
        return Menu::Lock::Unavailable;
    case UI::Lock::AtLowest:
        return Menu::Lock::AtLowest;
    default:
        return static_cast<Menu::Lock>(Menu::kHostLock + static_cast<uint8_t>(lock));
    }
}

/// Immersive runs in this scope, each eye with a picture of its own (SettingOf).
bool ImmersiveDepthNow(const UI::SettingState& s) {
    return s.three_d.known && s.three_d.immersive_ok && s.three_d.immersive_eyes &&
           s.IsOn(SettingId::ImmersiveMode);
}

/// A row as PSXR's rules have it now: shown, its lock, its stored value (the scope's).
struct RowNow {
    bool shown = false;
    Menu::Lock lock = Menu::Lock::None;
    double stored = 0.0;
    bool own = false; ///< the game has its own value
};

RowNow Evaluate(const RowEntry& r, const UI::SettingState& s, const HostState& host) {
    RowNow now;
    const SettingId id = SettingOf(r, host.console, ImmersiveDepthNow(s));
    const UI::SettingRow& row = UI::GetSettingRow(id);
    const UI::SettingState in = ScopeFor(s, row);
    now.shown = UI::IsShown(row, in);
    UI::Lock lock = now.shown ? UI::GetLock(row, in) : UI::Lock::None;
    // Dominant Eye: one key, two places in PSXR's table (the 3D block's, the layers'); Azahar's
    // menu has the row in each block too.
    if (r.id == Id::DominantEye && !now.shown) {
        const UI::SettingRow& layer = UI::GetSettingRow(SettingId::LayerDominantEye);
        now.shown = UI::IsShown(layer, in);
        lock = now.shown ? UI::GetLock(layer, in) : UI::Lock::None;
    }
    now.lock = MenuLock(lock);
    // Dynamic Resolution only takes Immersive's steps off, and Quest / XR Elite take none.
    if (r.id == Id::DynamicResolution && host.android && now.lock == Menu::Lock::None) {
        now.lock = Menu::Lock::Unavailable;
    }
    now.stored = in.Get(id);
    now.own = !host.game.empty() && row.scope == UI::Scope::PerGame &&
              id != SettingId::GameType && // the game's in both scopes; Auto is its way back
              s.values.own.test(static_cast<std::size_t>(id));
    return now;
}

constexpr std::array<int, 4> kFastForwardSpeeds{150, 200, 300, 400}; // Azahar's choices
constexpr std::array<int, 3> kWindowScales{100, 150, 200};           // Azahar's kScaleSteps
constexpr std::array<int, 7> kCurveDegrees{0, 15, 30, 45, 60, 75, 90}; // Azahar's stops

int NearestIndex(const auto& steps, double v) {
    int best = 0;
    for (int i = 1; i < static_cast<int>(steps.size()); i++) {
        if (std::abs(steps[i] - v) < std::abs(steps[best] - v)) {
            best = i;
        }
    }
    return best;
}

/// Azahar's model field of a row from PSXR's stored value.
void Fill(Menu::MenuModel& m, Id id, double stored, const HostState& host) {
    const int v = static_cast<int>(std::lround(stored));
    switch (id) {
    case Id::MenuPausesGame:
        m.menu_pauses_game = v != 0;
        break;
    case Id::UseAllCpuCores: // PSXR next-picture
        m.use_all_cpu_cores = v != 0;
        break;
    case Id::Background: // PSXR next-picture: vr_background's value (the menu maps its index)
        m.background = std::clamp(static_cast<int>(std::lround(v)), 0, 2);
        break;
    case Id::KeyColor:
        m.key_color = std::clamp(static_cast<int>(std::lround(v)), 0, 2);
        break;
    case Id::MotionClarityNormal: // PSXR next-picture
        m.motion_clarity_normal = v != 0;
        break;
    case Id::WindowScale:
        m.window_scale = NearestIndex(kWindowScales, stored);
        break;
    case Id::FastForwardSpeed:
        m.fast_forward_speed = NearestIndex(kFastForwardSpeeds, stored);
        break;
    case Id::FastForwardAudio:
        m.fast_forward_audio = std::clamp(v, 0, 3);
        break;
    case Id::Autosave: // PSXR next-controls: Azahar's Saves rows
        m.autosave = v != 0;
        break;
    case Id::AutosaveEvery: // the slider's stop of the stored minutes
        m.autosave_every = Autosave::EveryIndex(v);
        break;
    case Id::AutosaveKeep:
        m.autosave_keep = Autosave::ClampKeep(v);
        break;
    case Id::Depth3d:
        m.depth_3d = v;
        break;
    case Id::Synthetic3d:
        m.synthetic_3d = std::clamp(v, 0, 2);
        break;
    case Id::HudDepth:
        m.hud_depth = v;
        break;
    case Id::Convergence:
        m.convergence = v;
        break;
    case Id::EyeTrackedConvergence:
        m.eye_tracked_convergence = v != 0;
        break;
    case Id::EyeConvergenceSpeed:
        m.eye_convergence_speed = std::clamp(v, 5, 100);
        break;
    case Id::HoloWindow:
        m.holo_window = v != 0;
        break;
    case Id::CameraZoom:
        m.camera_zoom = v;
        break;
    case Id::DominantEye:
        m.dominant_eye = std::clamp(v, 0, 2);
        break;
    case Id::InternalResolution:
        m.internal_resolution = v;
        break;
    case Id::TextureFilter:
        m.texture_filter = std::clamp(v, 0, 3);
        break;
    case Id::DynamicResolution:
        m.dynamic_resolution = v != 0;
        break;
    case Id::RefreshRate:
        m.refresh_rates = host.refresh_rates;
        m.refresh_rate = RefreshRate::IndexOf(host.refresh_rates, v);
        break;
    case Id::SuperResolution:
        m.super_resolution = v;
        break;
    case Id::SuperResolutionSharpness:
        m.super_resolution_sharpness = v;
        break;
    case Id::FrameGen:
        m.frame_gen = v;
        m.frame_gen_state = host.frame_gen_state;
        break;
    case Id::FrameGenFlow:
        m.frame_gen_flow = v;
        break;
    case Id::FoveatedRendering:
        m.foveated_rendering = v;
        break;
    case Id::FoveationInnerRadius:
        m.foveation_inner_radius = v;
        break;
    case Id::FoveationMiddleRadius:
        m.foveation_middle_radius = v;
        break;
    case Id::FoveationMiddleRate:
        m.foveation_middle_rate = v;
        break;
    case Id::FoveationOuterRate:
        m.foveation_outer_rate = v;
        break;
    case Id::Shader:
        m.shader = v;
        break;
    case Id::ShaderStrength:
        m.shader_strength = v;
        break;
    case Id::CrtCurvature:
        m.crt_curvature = v;
        break;
    case Id::LayerDepth:
        m.layer_depth = v;
        break;
    case Id::HostGameType:
        m.game_type = std::clamp(v, 0, 2);
        break;
    case Id::StereoStyle:
        m.stereo_style = v;
        break;
    case Id::DioramaVolume:
        m.diorama_volume = v;
        break;
    case Id::DioramaShadows:
        m.diorama_shadows = v;
        break;
    case Id::DioramaAutoDepth:
        m.diorama_auto_depth = v;
        break;
    case Id::InvertDepth:
        m.invert_depth = v != 0;
        break;
    case Id::DioramaShader:
        m.diorama_shader = v != 0;
        break;
    case Id::DepthEdges: // the choice's place in the row's (Overscan isn't one)
        m.depth_edges = std::max(0, UI::FindOption(UI::GetSettingRow(SettingId::EdgeFill).options, v));
        break;
    case Id::ImmersiveMode:
        m.immersive_mode = std::clamp(v, 0, 1);
        break;
    case Id::ShowStats:
        m.show_stats = v != 0;
        break;
    case Id::StatsPosition:
        m.stats_position = v;
        break;
    case Id::ShowControllers:
        m.show_controllers = v != 0;
        break;
    case Id::ControllersInFront:
        m.controllers_in_front = v;
        break;
    case Id::ScreenCurve:
        m.screen_curve = NearestIndex(kCurveDegrees, stored);
        break;
    case Id::ScreenShape: // HostScreenShapes' index is VR/aspect_ratio's value
        m.screen_shape = std::clamp(v, 0, 2);
        break;
    case Id::PrimaryScreenSize: // PSXR's Size is the screen's height: 1.0 m is 100 %
        m.primary_screen_size = static_cast<int>(std::lround(stored / Keys::kScreenHeightDefault * 100.0));
        break;
    case Id::WorldScale: // PSXR next-scale: the stop nearest the percent (a grip's is exact)
        m.world_scale_stop = FrameXr::Immersive::Names::WorldScaleStop(static_cast<float>(stored));
        break;
    case Id::CameraPullback: // PSXR n-immersive
        m.camera_pullback = v;
        break;
    case Id::ScaleX:
        m.scale_x = v;
        break;
    case Id::ScaleY:
        m.scale_y = v;
        break;
    case Id::HudSpacingX:
        m.hud_spacing_x = v;
        break;
    case Id::HudSpacingY:
        m.hud_spacing_y = v;
        break;
    default:
        break;
    }
}

/// PSXR's stored value of a row's new value (a choice's or menu item's index, a switch's 0 or 1,
/// a slider's value). False: the choice has nothing behind it in PSXR.
bool ToStored(Id id, int value, const HostState& host, const UI::SettingRow& row, double* out) {
    switch (id) {
    case Id::WindowScale:
        *out = kWindowScales[static_cast<std::size_t>(std::clamp(value, 0, 2))];
        return true;
    case Id::FastForwardSpeed:
        *out = kFastForwardSpeeds[static_cast<std::size_t>(std::clamp(value, 0, 3))];
        return true;
    case Id::AutosaveEvery: // PSXR next-controls: the slider's stop is kEveryMinutes' index
        *out = Autosave::EveryAt(value);
        return true;
    case Id::InternalResolution: // the menu's item: Nx is item N - 1
        *out = std::clamp(static_cast<double>(value + 1), row.minimum, row.options.empty()
                                                                         ? row.maximum
                                                                         : row.options.back().value);
        return true;
    case Id::RefreshRate:
        *out = RefreshRate::HzOf(host.refresh_rates, value);
        return true;
    case Id::Shader: { // the menu's item of the console's list (menu_rows.cpp HostShaders)
        const std::vector<int> list = Menu::ShadersFor(CapsFor(host.console));
        if (value < 0 || value >= static_cast<int>(list.size())) {
            return false;
        }
        *out = list[static_cast<std::size_t>(value)];
        return true;
    }
    case Id::ScreenCurve:
        *out = kCurveDegrees[static_cast<std::size_t>(std::clamp(value, 0, 6))];
        return true;
    case Id::Background: // PSXR next-picture: an index of BackgroundOptions (Azahar's mapping)
        *out = Menu::BackgroundValue(host.passthrough_ok, value);
        return true;
    case Id::PrimaryScreenSize:
        *out = std::clamp(value / 100.0 * Keys::kScreenHeightDefault, row.minimum, row.maximum);
        return true;
    case Id::WorldScale: { // PSXR next-scale: the slider's stop (Azahar's menu_panel.cpp)
        const auto& stops = FrameXr::Immersive::Names::kWorldScaleStops;
        *out = stops[static_cast<std::size_t>(std::clamp(value, 0, static_cast<int>(stops.size()) - 1))];
        return true;
    }
    case Id::DepthEdges: // the choice's place in the row's
        if (value < 0 || value >= static_cast<int>(row.options.size())) {
            return false;
        }
        *out = row.options[static_cast<std::size_t>(value)].value;
        return true;
    default:
        break;
    }
    if (row.kind == UI::RowKind::Switch) {
        *out = value != 0 ? 1.0 : 0.0;
    } else if (row.kind == UI::RowKind::Slider) {
        *out = std::clamp(static_cast<double>(value), row.minimum, row.maximum);
    } else { // Azahar's choices are PSXR's values, in order
        *out = value;
        if (!row.options.empty() && UI::FindOption(row.options, value) < 0) {
            return false;
        }
    }
    return true;
}

} // namespace

Menu::CoreCaps CapsFor(UI::Console console) {
    switch (console) {
    case UI::Console::PS1:
        return Menu::CoreCaps::ForPS1();
    case UI::Console::PSP:
        return Menu::CoreCaps::ForPSP();
    default:
        return Menu::CoreCaps::ForPS2();
    }
}

void BuildModel(const SettingsStore& store, const HostState& host, int scope,
                Menu::MenuModel* model) {
    Menu::MenuModel& m = *model;
    const UI::SettingState s = StateFor(store, host, scope);
    const bool playing = !host.game.empty();
    m.core = CapsFor(host.console);
    // 3D Conversion and the rows under it: the running core can draw the game in 3D.
    m.core.has_stereo_3d = !host.three_d.known || host.three_d.has_3d;
    m.game_title = host.title;
    m.scope = playing ? std::clamp(scope, 0, 1) : 0;
    m.locked = {};
    m.game_value = {};
    if (!playing) {
        m.locked[static_cast<std::size_t>(Id::Scope)] = Menu::Lock::NoGame;
        m.locked[static_cast<std::size_t>(Id::OptimizePreset)] = Menu::Lock::NoGame; // nothing to measure
    }
    m.passthrough_ok = host.passthrough_ok;
    m.gaze_available = host.gaze_available;
    m.cpu_narrowed = host.cpu_narrowed; // PSXR next-picture: Use All CPU Cores shows
    m.bfi_uneven_hz = host.bfi_uneven_hz; // PSXR next-picture: Black Frame Insertion's note
    m.quick_load_available = host.quick_save;
    m.save_slots.clear();
    for (int i = 0; i < kSlots; i++) {
        m.save_slots.push_back({i + 1, host.slots[static_cast<std::size_t>(i)], false});
    }
    m.autosaves = playing ? host.autosaves : std::vector<Menu::AutosaveCard>{};
    m.undo_load = playing ? host.undo_load : std::string();
    m.games.list = host.games;
    m.games.running = host.running;
    m.notice = host.notice; // PSXR covers: Download Thumbnails? (cover_feed.h ShellHooks)
    m.stats = host.stats;
    m.games.download_covers = s.IsOn(SettingId::DownloadGameCovers); // PSXR covers
    m.refresh_rates = host.refresh_rates;
    // PSXR next-files: Custom Shader's file, by its name (Azahar's custom_shader, the path's name)
    {
        const std::string own = StringFor(store, m.scope == 1 ? host.game : "", Keys::kCustomShader, "");
        m.custom_shader = own.empty() ? std::string() : std::filesystem::path(own).filename().string();
    }
    // Which rows show and their locks: the table's, each by PSXR's own rules (a row the game or
    // mode can't use shows locked with its reason); the tiles while a game runs.
    m.core.host_rows = {};
    m.core.host_tabs = 0;
    for (const RowEntry& r : Rows()) {
        bool shown = false;
        const auto i = static_cast<std::size_t>(r.id);
        if (r.id == Id::HostConsoleButton) { // the DualShock's Analog
            shown = playing && host.console != UI::Console::PSP;
            m.locked[i] = host.pad_mode_locked ? MenuLock(UI::Lock::PadModeLocked) : Menu::Lock::None;
        } else if (r.id == Id::FillView || r.id == Id::ImmersiveOffset) {
            // As the scales: where the picture is a window. The offset, every game's, never locks.
            const RowNow now = Evaluate(*FindRow(Id::ScaleX), s, host);
            shown = now.shown;
            if (r.id == Id::FillView) {
                m.locked[i] = now.lock;
            } else {
                const auto offset = ImmersiveWindow::OffsetSetting(store);
                m.immersive_offset = ImmersiveWindow::OffsetText(offset);
                m.immersive_offset_set = ImmersiveWindow::OffsetSet(offset);
            }
        } else if (r.setting == SettingId::None) {
            // PSXR next-picture: About with or without a game, as Azahar's (its window shows at
            // home), where PSXR's Window has a Qt window (the desktop).
            // More Settings the same.
            const bool in_window = r.id == Id::AboutApp || r.id == Id::MoreSettings;
            shown = r.id == Id::ResetPosition || (in_window && host.can_window) ||
                    (playing && !in_window &&
                     (r.id != Id::SwitchToFlat || host.can_flat) &&
                     (r.id != Id::AzaharWindow || host.can_window));
        } else {
            const RowNow now = Evaluate(r, s, host);
            shown = now.shown && (r.id != Id::WindowScale || host.can_window);
            Fill(m, r.id, now.stored, host);
            m.locked[i] = now.lock;
            // PSXR next-files: Azahar's Frame Generation has no lock without Lossless.dll: turned on,
            // the row says "Missing Lossless.dll" and Import Lossless.dll shows under it (the Qt
            // page, which has no import, keeps the lock)
            if (r.id == Id::FrameGen && now.lock == MenuLock(UI::Lock::NoLosslessDll)) {
                m.locked[i] = Menu::Lock::None;
            }
            m.game_value[i] = now.own;
            if (now.own && m.scope == 0 && now.lock == Menu::Lock::None) {
                m.locked[i] = Menu::Lock::GameValue;
            }
        }
        ShowRow(m.core, r.id, shown);
    }
    if (playing && host.hardcore) { // PSXR achievements: what its rules forbid
        for (const Id id : {Id::QuickLoad, Id::LoadState, Id::Cheat}) {
            m.locked[static_cast<std::size_t>(id)] = MenuLock(UI::Lock::Hardcore);
        }
    }
    ShowTab(m.core, Menu::Tab::Main, playing);
    if (!RowShown(m.core, Id::LayerDepth)) {
        m.layer_depth = 0; // a 3D game: nothing drops down under a row that isn't there
    }
    ShowTab(m.core, Menu::Tab::Settings, true);
    ShowTab(m.core, Menu::Tab::Position, true);
    SetConsoleButton(playing && host.console != UI::Console::PSP ? kAnalogButton : "");
    ShowTab(m.core, Menu::Tab::Controls, true);
    // PSXR next-controls: Edit Controls, for the running game's controller (menu_edit.cpp)
    ShowRow(m.core, Id::EditControls, playing);
    // The Controls tab's picture: the running game's controller (menu_panel.cpp SetPadDiagram).
    m.controls_page = 0;
    m.controls_picture_aspect = playing ? Controls::GetPadPictureAspect() : 0.0f;
    ShowTab(m.core, Menu::Tab::Stats, true);
    ShowTab(m.core, Menu::Tab::Host, true); // PSXR online: while there is a page (menu_online.cpp)
    // PSXR next-controls: Azahar's Saves header over Autosave, and Load State's Autosave card
    ShowRow(m.core, Id::SavesHeader, RowShown(m.core, Id::Autosave));
    ShowRow(m.core, Id::AutosaveCard, playing);
    // PSXR next-picture: Azahar's menu_panel.cpp: no controller models in passthrough (layer_plan.h);
    // the switch keeps its saved value, greyed. The game's own Background, as the session reads it.
    if (host.passthrough_ok &&
        std::lround(s.values.game[static_cast<std::size_t>(SettingId::Background)]) ==
            Keys::kBackgroundPassthrough) {
        for (const Id id : {Id::ShowControllers, Id::ControllersInFront}) {
            if (m.locked[static_cast<std::size_t>(id)] == Menu::Lock::None) {
                m.locked[static_cast<std::size_t>(id)] = Menu::Lock::InPassthrough;
            }
        }
    }
    // PSXR next-picture: Azahar's Help header over About
    ShowRow(m.core, Id::HelpHeader, RowShown(m.core, Id::AboutApp));
    // PSXR next-files: Azahar's Preload, where the core preloads a pack (PCSX2's Precache, DuckStation's
    // Preload Textures); PPSSPP has none
    ShowRow(m.core, Id::TexturePreload, playing && host.console != UI::Console::PSP);
    // PSXR covers: Azahar's Games header over Download Game Covers
    ShowRow(m.core, Id::GamesHeader, RowShown(m.core, Id::DownloadGameCovers));
    // and Download Thumbnails under it (Azahar's; the covers feed asks, then downloads)
    ShowRow(m.core, Id::DownloadThumbnails, RowShown(m.core, Id::DownloadGameCovers));
}

int CurrentValue(const SettingsStore& store, const HostState& host, int scope, Menu::Id id) {
    const RowEntry* entry = FindRow(id);
    if (!entry || entry->setting == SettingId::None) {
        return 0;
    }
    const UI::SettingState s = StateFor(store, host, scope);
    return static_cast<int>(std::lround(Evaluate(*entry, s, host).stored));
}

void SetSetting(SettingsStore& store, const HostState& host, int scope, Menu::Id id, int value,
                std::vector<Event>* events) {
    const RowEntry* entry = FindRow(id);
    if (!entry || entry->setting == SettingId::None) {
        VR_LOG_WARNING("menu: %s has no setting in PSXR", Menu::LabelFor(id).c_str());
        return;
    }
    const SettingId setting =
        SettingOf(*entry, host.console, ImmersiveDepthNow(StateFor(store, host, scope)));
    const UI::SettingRow& row = UI::GetSettingRow(setting);
    double stored = 0.0;
    if (!ToStored(id, value, host, row, &stored)) {
        VR_LOG_INFO("menu: %s choice %d has nothing behind it in PSXR", row.key.c_str(), value);
        return;
    }
    const bool per_game =
        scope == 1 && !host.game.empty() && row.scope == UI::Scope::PerGame;
    UI::WriteSetting(store, setting, stored, per_game ? UI::Scope::PerGame : UI::Scope::Global,
                     host.game);
    VR_LOG_INFO("menu: %s = %g (%s)", row.key.c_str(), stored, per_game ? "this game" : "global");
    events->push_back({Action::SettingChanged, per_game ? 1 : 0, {}, setting}); // index: per game
}

// PSXR next-files: Install from Zip's Custom Shader (Azahar's ZipShader): the file, and Shader on
// Custom. A file in one of the shader folders by its name (as the Qt page keeps it), else its path.
void PickCustomShader(SettingsStore& store, const std::string& path, bool per_game,
                      const std::string& game) {
    namespace fs = std::filesystem;
    std::string value = path;
    const fs::path file = fs::path(path).lexically_normal();
    for (const fs::path& folder : Post::ShaderFolders()) {
        if (file.parent_path() == folder.lexically_normal() &&
            Post::ResolveCustomShader(file.filename().string()) == folder / file.filename()) {
            value = file.filename().string();
        }
    }
    const bool own = per_game && !game.empty();
    store.Set(own ? PerGameKey(Keys::kCustomShader, game) : std::string(Keys::kCustomShader), value);
    UI::WriteSetting(store, SettingId::Shader, static_cast<double>(Post::PostShaderId::Custom),
                     own ? UI::Scope::PerGame : UI::Scope::Global, game);
    VR_LOG_INFO("menu: Custom Shader = %s (%s)", value.c_str(), own ? "this game" : "global");
}

void UseGlobal(SettingsStore& store, const HostState& host, Menu::Id id,
               std::vector<Event>* events) {
    const RowEntry* entry = FindRow(id);
    if (!entry || entry->setting == SettingId::None || host.game.empty()) {
        return;
    }
    const SettingId setting =
        SettingOf(*entry, host.console, ImmersiveDepthNow(StateFor(store, host, 1)));
    const UI::SettingRow& row = UI::GetSettingRow(setting);
    store.Erase(PerGameKey(row.key, host.game));
    VR_LOG_INFO("menu: %s follows the global value again", row.key.c_str());
    events->push_back({Action::SettingChanged, 0, {}, setting});
}

} // namespace PSXR::VR::SharedMenu
