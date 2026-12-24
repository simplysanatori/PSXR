// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include "frame_xr/input/controls_in_use.h" // AzaharVR: texts follow the controllers
#include "frame_xr/refresh_rate.h"
#include "frame_xr/menu/tab_menu.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "common/frame_product.h"
#include "common/cover_strings.h"
#include "common/layer_depth.h"
#include "frame_xr/immersive_names.h" // AzaharFrame kiu
#include "frame_xr/input/controller_names.h" // AzaharVR pchelp
#include "frame_xr/menu/ds_drawing.h"
#include "frame_xr/menu/md3_fonts.h"
#include "frame_xr/immersive_layout.h" // AzaharFrame natural: World Scale's stops
#include "video_core/vr_hud_spacing.h"   // AzaharFrame hudmove: HUD Spacing's range

namespace FrameXr::Menu {

namespace Sym = ::FrameXr::Menu::Icon;

namespace {

/// "Azahar's Window": the product's own name (common/frame_product.h kShortName).
std::string WindowName() {
    return std::string(Common::FrameProduct::kShortName) + "'s Window";
}

// Layout (dp). The rail on the left, the pane (the tab's content) to its right.
constexpr float kRailW = 104.0f;
constexpr float kRailItemH = 72.0f; // AzaharFrame ui3: 80 until the seventh tab (Homebrew)
constexpr float kPaneMargin = 12.0f;
constexpr float kPaneRadius = 24.0f;
constexpr float kPad = 24.0f;      ///< inside the pane
constexpr float kControlH = 48.0f; ///< segmented buttons, menu buttons, the rows' buttons
constexpr float kLabelGap = 24.0f; ///< between a row's label and its control
constexpr float kRowCloseH = 60.0f; ///< the closest rows stand (DrawRows), 12 dp between controls
constexpr float kStatRowH = 44.0f;
constexpr int kSlots = 10;

/// Which of the DS's screens Layer Depth is for, in the order of ds_depth_on.
constexpr const char* kDepthOnLabel = "Depth On";
const std::vector<std::string> kDepthOnChoices{"Both Screens", "DS Top Screen", "DS Bottom Screen"}; // owner 2026-12-08
const std::vector<std::string> kDepthOnSlotChoices{"Both Screens", "Primary Screen",
                                                   "Secondary Screen"};
/// Whether they are the DS's screens or the slots, in the order of ds_depth_by_slot.
constexpr const char* kDepthFollowsLabel = "Depth Follows";
const std::vector<std::string> kDepthFollowsChoices{"DS Screens", "Primary & Secondary"};

struct TabInfo {
    const char* label;
    char32_t icon;
};
constexpr std::array<TabInfo, static_cast<int>(Tab::Count)> kTabs{{
    {"Main", Sym::kHome},
    {"Position", Sym::kOpenWith},
    {"Stats", Sym::kMonitoring},
    {"Controls", Sym::kStadiaController},
    {"Mods", Sym::kExtension}, // AzaharFrame cheatstab
    {"Homebrew", Sym::kDeployedCode}, // AzaharFrame ui3
    {"Settings", Sym::kSettings},
    {"Games", 0}, // AzaharVR: DrawGamesIcon
    {"", 0},      // the host's own (HostPage)
}};
/// AzaharVR: the rail's order, Games after Main.
constexpr std::array<Tab, static_cast<int>(Tab::Count)> kRailOrder{
    Tab::Main,     Tab::Games, Tab::Position, Tab::Controls, Tab::Mods,
    Tab::Homebrew, Tab::Host,  Tab::Stats,    Tab::Settings};
constexpr float kRailItemSmallH = 64.0f; ///< AzaharVR: with more tabs than fit at kRailItemH

} // namespace

// AzaharFrame menuux: Button, a full-width tonal button (Fill View).
// AzaharFrame autosave: Header, a group's subheader ("Saves") as tall as a row (the list scrolls
// in whole rows). AzaharFrame kiu132: outside the unnamed namespace, so TabMenu's row drawing
// (DrawRowItems, tab_menu.h) can take them.
enum class RowKind { Switch, Segmented, Slider, MenuButton, Offset, Link, Button, Header };

struct Row {
    Id id;
    RowKind kind;
    Lock lock = Lock::None;
    bool on = false;   ///< Switch
    int selected = 0;  ///< Segmented, MenuButton
    float t = 0.0f;    ///< Slider
    int stops = 0;     ///< Slider
    std::string value; ///< Slider, Offset; a MenuButton's value when it is none of its options
    /// AzaharFrame fovaxis: a short note under the label: "May Warp" in the error colour
    /// (`note_warn`), otherwise in the label's secondary colour
    std::string note;
    bool note_warn = false;
    bool Enabled() const {
        return lock == Lock::None;
    }
};

namespace {

std::string Format(const char* f, double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), f, v);
    return buf;
}

std::string SliderText(Id id, float value) {
    if (id == Id::GameFov || id == Id::ScreenGap) {
        return Format("%.0f\u00b0", value);
    }
    if (id == Id::CameraZoom) {
        return value <= 100.5f ? "Off" : Format("%.2fx", value / 100.0f);
    }
    if (id == Id::CameraPullback) {
        return std::abs(value) < 0.5f
                   ? "Off"
                   : Format(value > 0.0f ? "+%.2f m" : "%.2f m", value / 100.0f);
    }
    if (id == Id::Depth3d) {
        return Format("%.0f%%", value);
    }
    if (id == Id::ScaleX || id == Id::ScaleY || id == Id::HudDepth || id == Id::Convergence) {
        return Format(value > 0.5f ? "+%.0f" : "%.0f", value) +
               (id == Id::HudDepth || id == Id::Convergence ? "" : "%");
    }
    if (id == Id::ScreenCurve || id == Id::MarginX || id == Id::MarginY) { // the stop's own text
        const auto& stops = OptionsFor(id);
        return stops[static_cast<std::size_t>(
            std::clamp(std::lround(value), 0L, static_cast<long>(stops.size()) - 1))];
    }
    if (id == Id::WorldScale) { // AzaharFrame natural: the stop's percent, "100%" too
        const int i = std::clamp(static_cast<int>(std::lround(value)), 0,
                                 static_cast<int>(Immersive::Layout::kWorldScaleStops.size()) - 1);
        return Immersive::Names::WorldScaleText(
            Immersive::Layout::kWorldScaleStops[static_cast<std::size_t>(i)]);
    }
    if (id == Id::ReticleSpeed || id == Id::GyroSensitivity || id == Id::TurnSpeed ||
        id == Id::TurnSpeedVertical) { // AzaharFrame fixa
        // AzaharFrame reticle: tenths of 1x, "2.0x" (AzaharFrame kiugyro: the gyro's too)
        return Format("%.1fx", value / 10.0f);
    }
    if (id == Id::TurnZone || id == Id::RecoilCharged || id == Id::RecoilRapid ||
        id == Id::WeaponScale || id == Id::ProjectileSize || id == Id::ProjectileSpeed ||
        id == Id::WeaponOpacity || id == Id::ProjectileOpacity ||
        id == Id::MuzzleFlashSize || id == Id::HudSpacingX || id == Id::HudSpacingY ||
        id == Id::FoveationInnerRadius || id == Id::FoveationMiddleRadius ||
        id == Id::KiuBottomSize || id == Id::WristScreenSize || id == Id::PrimaryScreenSize ||
        id == Id::SecondaryScreenSize || id == Id::KiuBottomOpacity || id == Id::WristScreenOpacity || id == Id::KiuReticleSize ||
        id == Id::KiuMarkerSize || // AzaharVR
        id == Id::KiuTalkPortraitsOpacity || // AzaharFrame kiuaim
        id == Id::KiuPowerMenuOpacity || // AzaharFrame kiuaim
        id == Id::KiuHudOpacity || // AzaharFrame kiuhs3a
        id == Id::KiuPitOpacity) { // AzaharFrame kiugyro: "10%" (kiufix: the strengths, the scale; kiuopacity: the opacities; kiuweap2: the flash's size)
        return Format("%.0f%%", value);
    }
    if (id == Id::KiuWristAngle || id == Id::WristScreenAngle) { // AzaharFrame kiu140
        return Format("%.0f\u00B0", value);
    }
    if (id == Id::KiuWristAlong || id == Id::WristScreenAlong) { // AzaharFrame kiu140
        return Format("%.0f cm", value);
    }
    if (id == Id::KiuHudSize) { // AzaharFrame kiu140
        return Format("%.0f%%", value);
    }
    if (id == Id::KiuHudAcross) { // AzaharFrame kiu140
        return Format("%.0f\u00B0", value);
    }
    if (id == Id::KiuHudHeight) { // AzaharFrame kiu140
        return Format("%.0f\u00B0", value);
    }
    if (id == Id::KiuBarAcross) { // AzaharFrame kiu140
        return Format("%.0f\u00B0", value);
    }
    if (id == Id::KiuBarHeight) { // AzaharFrame kiu140
        return Format("%.0f\u00B0", value);
    }
    if (id == Id::KiuScoreAcross) { // AzaharFrame kiu140
        return Format("%.0f\u00B0", value);
    }
    if (id == Id::KiuPowerMenuAcross || id == Id::KiuPowerMenuHeight ||
        id == Id::KiuPortraitsAcross || id == Id::KiuPortraitsHeight) { // AzaharFrame kiuaim
        return Format("%.0f\u00B0", value);
    }
    if (id == Id::KiuScoreHeight) { // AzaharFrame kiu140
        return Format("%.0f\u00B0", value);
    }
    if (id == Id::KiuSubtitleHeight) { // AzaharFrame kiu140
        return Format("%.0f\u00B0", value);
    }
    if (id == Id::KiuSubtitleSize) { // AzaharFrame kiu140
        return Format("%.0f%%", value);
    }
    if (id == Id::LayerDepth && value < 0.5f) {
        return "Off";
    }
    if (id == Id::Ds3dDepth || id == Id::ShaderStrength || id == Id::CrtCurvature ||
        id == Id::SuperResolutionSharpness || id == Id::EyeConvergenceSpeed ||
        id == Id::FrameGenFlow || id == Id::GazeDimAmount) {
        return Format("%.0f%%", value);
    }
    if (id == Id::KiuMarkerSize && value < 17.5f) { // AzaharVR: Markers' Off
        return "Off";
    }
    if (id == Id::AutosaveEvery) { // AzaharFrame autosave: the stop's minutes
        const int i = std::clamp(static_cast<int>(std::lround(value)), 0,
                                 static_cast<int>(kAutosaveEvery.size()) - 1);
        return std::to_string(kAutosaveEvery[static_cast<std::size_t>(i)]) + " Min";
    }
    return Format("%.0f", value);
}

// AzaharFrame kiu132: the row of an Angel's Aim option with its value: the Angel's Aim page's rows
// are made of these (DrawAimRows).
Row RowFor(Id id, const MenuModel& m) {
    Row r{id, RowKind::Switch, m.locked[static_cast<std::size_t>(id)]};
    const auto slider = [&](int value) {
        r.kind = RowKind::Slider;
        const SliderRange sr = SliderFor(id);
        const float v = std::clamp(static_cast<float>(value), sr.min, sr.max);
        r.t = (v - sr.min) / (sr.max - sr.min);
        r.value = SliderText(id, v);
        // Aiming's sliders show their stops (Reticle Speed's rule, on the Controls tab too); the
        // first-person ones none.
        const auto& controls = ControlsScopeRows();
        if ((KiuOnlyControlsRow(id) ||
             std::find(controls.begin(), controls.end(), id) != controls.end()) &&
            sr.step > 1.5f) {
            r.stops = static_cast<int>((sr.max - sr.min) / sr.step);
        }
    };
    const auto segmented = [&](int selected) {
        r.kind = RowKind::Segmented;
        r.selected = selected;
    };
    const auto on_off = [&](bool on) {
        r.kind = RowKind::Switch;
        r.on = on;
    };
    switch (id) {
    case Id::GyroAim:
        segmented(AimingIndexOf(m.gyro_aim));
        break;
    case Id::GyroSensitivity:
        slider(m.gyro_sensitivity);
        break;
    case Id::TriggerLayout:
        segmented(TriggerLayoutIndexOf(m.trigger_layout));
        break;
    case Id::Recoil:
        on_off(m.recoil);
        break;
    case Id::RecoilCharged:
        slider(m.recoil_charged);
        break;
    case Id::RecoilRapid:
        slider(m.recoil_rapid);
        break;
    case Id::WeaponInHand:
        on_off(m.weapon_in_hand);
        break;
    case Id::WeaponOpacity:
        slider(m.weapon_opacity);
        break;
    case Id::WeaponSize:
        segmented(std::clamp(m.weapon_size, 0, 1));
        break;
    case Id::WeaponScale:
        slider(m.weapon_scale);
        break;
    case Id::MuzzleFlash:
        on_off(m.muzzle_flash);
        break;
    case Id::MuzzleFlashSize:
        slider(m.flash_size);
        break;
    case Id::Projectiles:
        on_off(m.projectiles);
        break;
    case Id::ProjectileOpacity:
        slider(m.projectile_opacity);
        break;
    case Id::ProjectileSize:
        slider(m.projectile_size);
        break;
    case Id::ProjectileSpeed:
        slider(m.projectile_speed);
        break;
    case Id::LaserSight:
        on_off(m.laser_sight);
        break;
    case Id::KeepOnScreen:
        on_off(m.keep_on_screen);
        break;
    case Id::GripFreesAim:
        segmented(std::clamp(m.grip_frees_aim, 0, 1));
        break;
    case Id::TurnZoneFrom:
        segmented(std::clamp(m.turn_zone_from, 0, 1));
        break;
    case Id::TurnZone:
        slider(m.turn_zone);
        break;
    case Id::TurnSpeed:
        slider(m.turn_speed);
        break;
    case Id::TurnSpeedVertical:
        slider(m.turn_speed_vertical);
        break;
    case Id::CalibrateAim: // drawn with its own buttons (DrawRowItems)
    case Id::KiuBottomReset:
        r.kind = RowKind::Button;
        break;
    case Id::KiuBottomScreen:
        segmented(std::clamp(m.kiu_bottom_screen, 0, 2));
        break;
    case Id::KiuBottomSize:
    case Id::WristScreenSize: // AzaharVR
        slider(m.kiu_bottom_size);
        break;
    case Id::KiuBottomOpacity:
    case Id::WristScreenOpacity: // AzaharVR
        slider(m.kiu_bottom_opacity);
        break;
    case Id::KiuOverShoulder: // AzaharFrame kiu133: Camera
        segmented(std::clamp(m.kiu_view, 0, kGameCameraOffered ? 2 : 1));
        break;
    case Id::KiuPitOpacity:
        slider(m.kiu_pit_opacity);
        break;
    case Id::KiuSnapTurn:
        segmented(std::clamp(m.kiu_snap_turn, 0, static_cast<int>(kSnapTurnDegrees.size()) - 1));
        break;
    case Id::KiuWristAngle: // AzaharFrame kiu140
    case Id::WristScreenAngle: // AzaharVR
        slider(m.kiu_wrist_angle);
        break;
    case Id::KiuWristAlong: // AzaharFrame kiu140
    case Id::WristScreenAlong: // AzaharVR
        slider(m.kiu_wrist_along);
        break;
    case Id::KiuCutscenes: // AzaharFrame kiu140
        segmented(std::clamp(m.kiu_cutscenes, 0, 1));
        break;
    case Id::KiuHud: // AzaharFrame kiu140
        segmented(std::clamp(m.kiu_hud, 0, 1));
        break;
    case Id::KiuHudSize: // AzaharFrame kiu140
        slider(m.kiu_hud_size);
        break;
    case Id::KiuHudOpacity: // AzaharFrame kiuhs3a
        slider(m.kiu_hud_opacity);
        break;
    case Id::KiuArm: // AzaharFrame kiu140
        segmented(std::clamp(m.kiu_arm, 0, 1));
        break;
    case Id::KiuHudLinked: // AzaharFrame kiu140
        segmented(std::clamp(m.kiu_hud_linked, 0, 1));
        break;
    case Id::KiuHudAcross: // AzaharFrame kiu140
        slider(m.kiu_hud_across);
        break;
    case Id::KiuHudHeight: // AzaharFrame kiu140
        slider(m.kiu_hud_height);
        break;
    case Id::KiuBarAcross: // AzaharFrame kiu140
        slider(m.kiu_bar_across);
        break;
    case Id::KiuBarHeight: // AzaharFrame kiu140
        slider(m.kiu_bar_height);
        break;
    case Id::KiuScoreAcross: // AzaharFrame kiu140
        slider(m.kiu_score_across);
        break;
    case Id::KiuScoreHeight: // AzaharFrame kiu140
        slider(m.kiu_score_height);
        break;
    case Id::KiuSubtitleHeight: // AzaharFrame kiu140
        slider(m.kiu_subtitle_height);
        break;
    case Id::KiuSubtitleSize: // AzaharFrame kiu140
        slider(m.kiu_subtitle_size);
        break;
    case Id::KiuPowerMenu: // AzaharFrame kiuaim
        segmented(std::clamp(m.kiu_power_menu, 0, 4));
        break;
    case Id::KiuPowerMenuAcross:
        slider(m.kiu_power_menu_across);
        break;
    case Id::KiuPowerMenuHeight:
        slider(m.kiu_power_menu_height);
        break;
    case Id::KiuPowerMenuOpacity:
        slider(m.kiu_power_menu_opacity);
        break;
    case Id::KiuStickClick: // AzaharFrame kiucam
        segmented(std::clamp(m.kiu_stick_click, 0, 1));
        break;
    case Id::Kiu60Fps: // AzaharFrame kiu60
        segmented(std::clamp(m.kiu_60fps, 0, 1));
        break;
    case Id::Pd3dsCamera:
        segmented(std::clamp(m.pd3ds_camera, 0, 1));
        break;
    case Id::Pd3dsZoom:
        segmented(std::clamp(m.pd3ds_zoom, 0, 2));
        break;
    case Id::PokeHudUpscaling:
        segmented(std::clamp(m.poke_hud_upscaling, 0, 3));
        break;
    case Id::Pd3dsCompanion:
        segmented(std::clamp(m.pd3ds_companion, 0, 1));
        break;
    case Id::Pd3dsCompanionLocation:
        segmented(std::clamp(m.pd3ds_companion_location, 0, 1));
        break;
    case Id::PdCompanionFlat:
        segmented(std::clamp(m.pd_companion_flat, 0, 1));
        break;
    case Id::FoveatedRendering: // AzaharVR foveation
        segmented(std::clamp(m.foveated_rendering, 0, 3));
        break;
    case Id::SuperResolution:
        segmented(std::clamp(m.super_resolution, 0, 3));
        break;
    case Id::SuperResolutionSharpness:
        slider(m.super_resolution_sharpness);
        break;
    case Id::MetaSuperResolution:
        segmented(std::clamp(m.meta_super_resolution, 0, 2));
        break;
    case Id::FrameGen:
        segmented(std::clamp(m.frame_gen, 0, 5));
        break;
    case Id::FrameGenFlow:
        slider(m.frame_gen_flow);
        break;
    case Id::FoveationInnerRadius:
        slider(m.foveation_inner_radius);
        break;
    case Id::FoveationMiddleRadius:
        slider(m.foveation_middle_radius);
        break;
    case Id::FoveationMiddleRate:
        segmented(std::clamp(m.foveation_middle_rate, 0, 4));
        break;
    case Id::FoveationOuterRate:
        segmented(std::clamp(m.foveation_outer_rate, 0, 4));
        break;
    case Id::KiuHideOffHand: // AzaharFrame kiuhands
        segmented(std::clamp(m.kiu_hide_off_hand, 0, 1));
        break;
    case Id::KiuTalkPortraits: // AzaharFrame kiuaim
        segmented(std::clamp(m.kiu_talk_portraits, 0, 1));
        break;
    case Id::KiuBottomHudHeader: // AzaharFrame kiuhud2
        r.kind = RowKind::Header;
        break;
    case Id::KiuBottomHudHearts:
        on_off(m.kiu_bottom_hud_hearts);
        break;
    case Id::KiuBottomHudItems:
        on_off(m.kiu_bottom_hud_items);
        break;
    case Id::KiuBottomHudPopup:
        on_off(m.kiu_bottom_hud_popup);
        break;
    case Id::KiuTalkPortraitsOpacity:
        slider(m.kiu_talk_portraits_opacity);
        break;
    case Id::KiuPortraitsLinked:
        segmented(std::clamp(m.kiu_portraits_linked, 0, 1));
        break;
    case Id::KiuPortraitsAcross:
        slider(m.kiu_portraits_across);
        break;
    case Id::KiuPortraitsHeight:
        slider(m.kiu_portraits_height);
        break;
    case Id::KiuReticleSize:
        slider(m.kiu_reticle_size);
        break;
    case Id::KiuMarkerSize: // AzaharVR
        slider(m.kiu_marker_size);
        break;
    default:
        break;
    }
    return r;
}

/// AzaharVR: the options of what draws the Secondary Screen (RowsFor leaves out the others').
template <typename MakeRow>
void OptionRows(const MenuModel& m, std::vector<Row>& rows, const MakeRow& row) {
    rows.push_back(row(Id::GbaDsHeader, RowKind::Header));
    rows.push_back(row(Id::RotatePages, RowKind::Switch, 0, m.gba_rotate_pages));
    rows.push_back(row(Id::TurnPage, RowKind::Button));
    rows.push_back(
        row(Id::MapRefresh, RowKind::Segmented, std::clamp(m.gba_map_refresh, 0, 3)));
    rows.push_back(row(Id::PokeDaisyHeader, RowKind::Header));
    for (const Id id : {Id::AutoRun, Id::RunIndoors, Id::WildEncounters, Id::ReusableTms,
                        Id::InstantText, Id::TradeEvolutions, Id::PokeHud, Id::QuickMenuStyle,
                        Id::PokeDarkMode, Id::BattleInfo, Id::BattleHints, Id::OneTapMoves,
                        Id::BattleStyle}) {
        const auto option = *OptionOf(id);
        const bool on = (m.core.driver_options_on & DriverOptionBit(option)) != 0;
        const bool choice = id == Id::QuickMenuStyle || id == Id::BattleStyle;
        Row r = choice ? row(id, RowKind::Segmented, on ? 1 : 0)
                       : row(id, RowKind::Switch, 0, on);
        if (r.lock == Lock::None && OptionEditsGame(option) && !m.gba_allow_editing) {
            r.lock = Lock::EditingOff;
        }
        rows.push_back(r);
        if (id == Id::PokeHud) { // under it: how the HUD is drawn bigger
            rows.push_back(row(Id::PokeHudUpscaling, RowKind::Segmented,
                               std::clamp(m.poke_hud_upscaling, 0, 3)));
        }
    }
}

/// Every console's rows; RowsFor keeps the running game's.
namespace {
/// Next-gen 3D: the 3D Convergence slider at `value` (-100..+100); `row` makes the row.
template <typename MakeRow>
Row ConvergenceRow(MakeRow& row, int value) {
    Row r = row(Id::Convergence, RowKind::Slider);
    const SliderRange cr = SliderFor(Id::Convergence);
    const float cv = std::clamp(static_cast<float>(value), cr.min, cr.max);
    r.t = (cv - cr.min) / (cr.max - cr.min);
    r.value = SliderText(Id::Convergence, cv);
    return r;
}
} // namespace

std::vector<Row> AllRowsFor(Tab tab, const MenuModel& m, SettingsSection section) {
    const auto lock = [&m](Id id) { return m.locked[static_cast<std::size_t>(id)]; };
    const auto row = [&](Id id, RowKind kind, int selected = 0, bool on = false) {
        Row r{id, kind, lock(id)};
        r.selected = selected;
        r.on = on;
        return r;
    };
    std::vector<Row> rows;
    if (tab == Tab::Position) {
        if (m.pc_scheme) { // AzaharVR: the grips are L and R in a game; here they grab the screens
            rows.push_back(row(Id::MoveScreensMode, RowKind::Button));
        }
        rows.push_back(row(Id::ScreenLayout, RowKind::Segmented, m.screen_layout));
        rows.push_back(row(Id::DsScreenRotation, RowKind::Segmented,
                           std::clamp(m.ds_screen_rotation, 0, 2)));
        // AzaharVR: the Secondary Screen on the wrist (Angel's Aim has its own rows)
        if (m.screen_layout == 2 &&
            !AngelsAimRowsShown(m.mods.angels_aim.shown && m.mods.angels_aim.mapped,
                                m.immersive_mode)) {
            const auto wrist = [&](Id id, int value) {
                Row w = row(id, RowKind::Slider);
                const SliderRange range = SliderFor(id);
                const float at = std::clamp(static_cast<float>(value), range.min, range.max);
                w.t = (at - range.min) / (range.max - range.min);
                w.value = SliderText(id, at);
                rows.push_back(w);
            };
            wrist(Id::WristScreenSize, m.wrist_screen_size);
            wrist(Id::WristScreenOpacity, m.wrist_screen_opacity);
            wrist(Id::WristScreenAngle, m.wrist_screen_angle);
            wrist(Id::WristScreenAlong, m.wrist_screen_along);
        } else if (!m.second_free) { // it follows the main one
            Row gap = row(Id::ScreenGap, RowKind::Slider);
            const SliderRange gr = SliderFor(Id::ScreenGap);
            const float at = std::clamp(static_cast<float>(m.screen_gap), gr.min, gr.max);
            gap.t = (at - gr.min) / (gr.max - gr.min);
            gap.value = SliderText(Id::ScreenGap, at);
            rows.push_back(gap);
        }
        {
            Row ps = row(Id::PrimaryScreenSize, RowKind::Slider);
            const SliderRange pr = SliderFor(Id::PrimaryScreenSize);
            const float pv = std::clamp(static_cast<float>(m.primary_screen_size), pr.min, pr.max);
            ps.t = (pv - pr.min) / (pr.max - pr.min);
            ps.value = SliderText(Id::PrimaryScreenSize, pv);
            rows.push_back(ps);
        }
        if (m.screen_layout != 2) {
            Row ss = row(Id::SecondaryScreenSize, RowKind::Slider);
            const SliderRange sr = SliderFor(Id::SecondaryScreenSize);
            const float sv =
                std::clamp(static_cast<float>(m.secondary_screen_size), sr.min, sr.max);
            ss.t = (sv - sr.min) / (sr.max - sr.min);
            ss.value = SliderText(Id::SecondaryScreenSize, sv);
            rows.push_back(ss);
        }
        rows.push_back(row(Id::HideBottomScreen, RowKind::Switch, 0, m.hide_bottom_screen));
        if (m.gaze_available) {
            rows.push_back(row(Id::GazeDimSecondary, RowKind::Switch, 0, m.gaze_dim_secondary));
            if (m.gaze_dim_secondary) { // drops down under it while it is on
                Row dim = row(Id::GazeDimAmount, RowKind::Slider);
                const SliderRange dr = SliderFor(Id::GazeDimAmount);
                const float dv = std::clamp(static_cast<float>(m.gaze_dim_amount), dr.min, dr.max);
                dim.t = (dv - dr.min) / (dr.max - dr.min);
                dim.value = SliderText(Id::GazeDimAmount, dv);
                rows.push_back(dim);
            }
        }
        rows.push_back(row(Id::FreeScreenPosition, RowKind::Switch, 0, m.free_screen_position));
        rows.push_back(row(Id::MoveScreens, RowKind::Segmented, m.move_screens)); // AzaharFrame menu
        rows.push_back(row(Id::ScreenShape, RowKind::MenuButton, m.screen_shape));
        Row curve = row(Id::ScreenCurve, RowKind::Slider);
        const SliderRange cr = SliderFor(Id::ScreenCurve);
        const float curve_at = std::clamp(static_cast<float>(m.screen_curve), cr.min, cr.max);
        curve.t = (curve_at - cr.min) / (cr.max - cr.min);
        curve.stops = static_cast<int>(cr.max - cr.min);
        curve.value = SliderText(Id::ScreenCurve, curve_at);
        rows.push_back(curve);
        Row offset = row(Id::ImmersiveOffset, RowKind::Offset);
        offset.value = m.immersive_offset;
        offset.on = m.immersive_offset_set;
        rows.push_back(offset);
    } else if (tab == Tab::Settings) {
        // Render Margin and on: the Full (6DoF) modes only.
        const auto full = [&](Row r) {
            if (r.lock == Lock::None && m.immersive_mode < HostFullModeFrom()) {
                r.lock = Lock::FullOnly;
            }
            return r;
        };
        // AzaharVR: Console (DS, GBA and Game Boy games): what is used while playing first.
        if (section == SettingsSection::Console) {
            if (!HostConsoleButton().empty()) { // the host's own button
                rows.push_back(row(Id::HostConsoleButton, RowKind::Button));
            }
            Row solar = row(Id::GbaSolarLevel, RowKind::Slider);
            const SliderRange sr = SliderFor(Id::GbaSolarLevel);
            const float sv = std::clamp(static_cast<float>(m.gba_solar_level), sr.min, sr.max);
            solar.t = (sv - sr.min) / (sr.max - sr.min);
            solar.stops = 10;
            solar.value = SliderText(Id::GbaSolarLevel, sv);
            rows.push_back(solar);
            rows.push_back(row(Id::DsMicBlow, RowKind::Button));
            rows.push_back(row(Id::DsLidToggle, RowKind::Switch, 0, m.ds_lid_closed));
            rows.push_back(row(Id::SecondScreen, RowKind::Segmented,
                               SecondScreenIndex(m.core, m.gba_second_screen)));
            rows.push_back(row(Id::AllowGameEditing, RowKind::Switch, 0, m.gba_allow_editing));
            rows.push_back(row(Id::DsTouchEnabled, RowKind::Switch, 0, m.ds_touch_enabled));
            // AzaharVR ds-follow3d: DS games with a Secondary Screen
            rows.push_back(row(Id::DsPrimaryScreen, RowKind::Segmented,
                               std::clamp(m.ds_primary_screen, 0, 1)));
            rows.push_back(row(Id::DsConsoleMode, RowKind::Segmented,
                               std::clamp(m.ds_console_mode, 0, 2)));
            rows.push_back(row(Id::ImportSave, RowKind::Button));
            OptionRows(m, rows, row); // under headers of their own
            return rows;
        }
        // AzaharFrame autosave: in three sections (owner decision, round 2). General: the
        // settings that are the same in every game, and the list's end.
        if (section == SettingsSection::General) {
            rows.push_back(row(Id::Background, RowKind::Segmented,
                               BackgroundIndex(m.passthrough_ok, m.background)));
            // AzaharVR passthrough: Key Color drops down under it while it is Chroma Key.
            if (m.background == 2) {
                rows.push_back(row(Id::KeyColor, RowKind::Segmented, std::clamp(m.key_color, 0, 2)));
            }
            rows.push_back(row(Id::WindowScale, RowKind::Segmented, m.window_scale));
            rows.push_back(row(Id::FastForwardSpeed, RowKind::Segmented, m.fast_forward_speed));
            // AzaharFrame kiu2: a menu button, as Normal Speed (Experimental) does not fit a
            // segment (four choices beside the label).
            rows.push_back(row(Id::FastForwardAudio, RowKind::MenuButton, m.fast_forward_audio)); // ffaudio
            rows.push_back(row(Id::MenuPausesGame, RowKind::Switch, 0, m.menu_pauses_game)); // AzaharVR
            rows.push_back(row(Id::MenuSounds, RowKind::Switch, 0, m.menu_sounds));
            // AzaharVR cpuwide: only where the session narrowed the CPUs (the Frame); here in
            // General, as it helps every game (DS 3D too), not only Immersive Mode.
            if (m.cpu_narrowed) {
                rows.push_back(row(Id::UseAllCpuCores, RowKind::Switch, 0, m.use_all_cpu_cores));
            }
            // AzaharFrame autosave: the Saves group (the game's values in Per-Game); Every and
            // Keep greyed while Autosave is off.
            rows.push_back(row(Id::SavesHeader, RowKind::Header));
            rows.push_back(row(Id::Autosave, RowKind::Switch, 0, m.autosave));
            const auto saves = [&](Id id, float t, int stops, int value) {
                Row r = row(id, RowKind::Slider);
                if (r.lock == Lock::None && !m.autosave) {
                    r.lock = Lock::AutosaveOff;
                }
                r.t = t;
                r.stops = stops;
                r.value = SliderText(id, static_cast<float>(value));
                rows.push_back(r);
            };
            const int every = std::clamp(m.autosave_every, 0, 4);
            const int keep = std::clamp(m.autosave_keep, 1, 10);
            saves(Id::AutosaveEvery, static_cast<float>(every) / 4.0f, 4, every);
            saves(Id::AutosaveKeep, static_cast<float>(keep - 1) / 9.0f, 9, keep);
            if (TabShown(Tab::Games, m)) { // AzaharVR: covers
                rows.push_back(row(Id::GamesHeader, RowKind::Header));
                rows.push_back(
                    row(Id::DownloadGameCovers, RowKind::Switch, 0, m.games.download_covers));
                rows.push_back(row(Id::DownloadThumbnails, RowKind::Button));
            }
            rows.push_back(row(Id::MoreSettings, RowKind::Link));
            rows.push_back(row(Id::HelpHeader, RowKind::Header)); // AzaharFrame crashreport
            rows.push_back(row(Id::ReportProblem, RowKind::Link));
            rows.push_back(row(Id::AboutApp, RowKind::Link));
            return rows;
        }
        if (section == SettingsSection::Graphics) {
            // AzaharFrame menuux: the renderer's settings people change most, for VR.
            // Set over it in Azahar's window, a DS game is drawn at the highest here.
            const int factor = Common::AltCore::IsDs(m.core.kind)
                                   ? std::min(m.internal_resolution, kMaxResolution)
                                   : m.internal_resolution;
            Row res = row(Id::InternalResolution, RowKind::MenuButton, factor - 1);
            if (factor < 1 || factor > kMaxResolution) {
                res.value = factor < 1 ? "Auto" : std::to_string(factor) + "x";
                res.selected = -1;
            }
            rows.push_back(res);
            // Internal Resolution is its ceiling and 1x its floor: at 1x it has nothing to do.
            Row dynamic = row(Id::DynamicResolution, RowKind::Switch, 0, m.dynamic_resolution);
            if (dynamic.lock == Lock::None && m.internal_resolution == 1 &&
                !HostLocksDynamicResolution()) {
                dynamic.lock = Lock::AtLowest;
            }
            rows.push_back(dynamic);
            if (RefreshRate::Shown(m.refresh_rates)) { // AzaharVR
                rows.push_back(row(Id::RefreshRate, RowKind::Segmented, m.refresh_rate));
            }
            rows.push_back(row(Id::TextureFilter, RowKind::Segmented, m.texture_filter));
            rows.push_back(row(Id::OptimizePreset, RowKind::Button)); // AzaharVR: measures
            rows.push_back(
                row(Id::SuperResolution, RowKind::Segmented, std::clamp(m.super_resolution, 0, 3)));
            if (m.super_resolution > 0) {
                Row sharp = row(Id::SuperResolutionSharpness, RowKind::Slider);
                const SliderRange sr = SliderFor(Id::SuperResolutionSharpness);
                const float sv = std::clamp(static_cast<float>(m.super_resolution_sharpness),
                                            sr.min, sr.max);
                sharp.t = (sv - sr.min) / (sr.max - sr.min);
                sharp.value = SliderText(Id::SuperResolutionSharpness, sv);
                rows.push_back(sharp);
            }
            if (m.has_meta_super_resolution) {
                rows.push_back(row(Id::MetaSuperResolution, RowKind::Segmented,
                                   std::clamp(m.meta_super_resolution, 0, 2)));
            }
            {
                Row fg = row(Id::FrameGen, RowKind::Segmented, std::clamp(m.frame_gen, 0, 5));
                if (m.frame_gen > 0) {
                    if (m.frame_gen_state == 2) {
                        fg.note = "Missing Lossless.dll";
                        fg.note_warn = true;
                    } else if (m.frame_gen_state == 3) {
                        fg.note = "Unsupported GPU";
                        fg.note_warn = true;
                    } else if (m.frame_gen_state == 4) {
                        fg.note = "LSFG Error";
                        fg.note_warn = true;
                    } else if (m.frame_gen_state == 1) {
                        fg.note = "LSFG Active";
                    }
                }
                rows.push_back(fg);
                if (m.frame_gen > 0) {
                    // AzaharVR: the player's own Lossless.dll, from a file browser
                    rows.push_back(row(Id::ImportLosslessDll, RowKind::Link));
                    Row flow = row(Id::FrameGenFlow, RowKind::Slider);
                    const SliderRange fr = SliderFor(Id::FrameGenFlow);
                    const float fv = std::clamp(static_cast<float>(m.frame_gen_flow), fr.min,
                                                fr.max);
                    flow.t = (fv - fr.min) / (fr.max - fr.min);
                    flow.value = SliderText(Id::FrameGenFlow, fv);
                    rows.push_back(flow);
                }
            }
            // AzaharVR foveation: eye-tracked / fixed foveated rendering (works in Normal,
            // Wide, Synthetic 3D, and Immersive modes) and its ring controls while on.
            rows.push_back(row(Id::FoveatedRendering, RowKind::Segmented,
                               std::clamp(m.foveated_rendering, 0, 3)));
            if (m.foveated_rendering > 0) {
                for (const auto& [id, value] :
                     {std::pair{Id::FoveationInnerRadius, m.foveation_inner_radius},
                      std::pair{Id::FoveationMiddleRadius, m.foveation_middle_radius}}) {
                    Row r = row(id, RowKind::Slider);
                    const SliderRange sr = SliderFor(id);
                    const float v = std::clamp(static_cast<float>(value), sr.min, sr.max);
                    r.t = (v - sr.min) / (sr.max - sr.min);
                    r.value = SliderText(id, v);
                    rows.push_back(r);
                }
                rows.push_back(row(Id::FoveationMiddleRate, RowKind::Segmented,
                                   std::clamp(m.foveation_middle_rate, 0, 4)));
                rows.push_back(row(Id::FoveationOuterRate, RowKind::Segmented,
                                   std::clamp(m.foveation_outer_rate, 0, 4)));
            }
            {
                const auto sv = ShadersFor(m.core);
                const auto it = std::find(sv.begin(), sv.end(), m.shader);
                const int sel = it != sv.end() ? static_cast<int>(it - sv.begin()) : 0;
                rows.push_back(row(Id::Shader, RowKind::MenuButton, sel));
                if (m.shader == 7) {
                    Row browse = row(Id::BrowseShader, RowKind::Link);
                    browse.value = m.custom_shader.empty() ? "Browse..." : m.custom_shader;
                    rows.push_back(browse);
                    if (HostDrawsCustomInLayers() && !Is3ds(m.core)) {
                        rows.push_back(row(Id::DioramaShader, RowKind::Switch, 0, m.diorama_shader));
                    }
                } else if (m.shader > 0) {
                    Row strength = row(Id::ShaderStrength, RowKind::Slider);
                    const SliderRange sr = SliderFor(Id::ShaderStrength);
                    const float sv_val =
                        std::clamp(static_cast<float>(m.shader_strength), sr.min, sr.max);
                    strength.t = (sv_val - sr.min) / (sr.max - sr.min);
                    strength.value = SliderText(Id::ShaderStrength, sv_val);
                    rows.push_back(strength);
                    if (m.shader == 8 || m.shader == 5 || m.shader == 6) {
                        Row curv = row(Id::CrtCurvature, RowKind::Slider);
                        const SliderRange cr = SliderFor(Id::CrtCurvature);
                        const float cv =
                            std::clamp(static_cast<float>(m.crt_curvature), cr.min, cr.max);
                        curv.t = (cv - cr.min) / (cr.max - cr.min);
                        curv.value = SliderText(Id::CrtCurvature, cv);
                        rows.push_back(curv);
                    }
                    if (!Is3ds(m.core)) {
                        rows.push_back(row(Id::DioramaShader, RowKind::Switch, 0, m.diorama_shader));
                    }
                }
                if (m.shader > 0) {
                    rows.push_back(row(Id::ShaderSecondary, RowKind::Switch, 0, m.shader_secondary));
                }
            }
            {
                Row gb_pal = row(Id::GbPalette, RowKind::MenuButton, std::clamp(m.gb_palette, 0, 9));
                if (gb_pal.lock == Lock::None && m.core.is_gbc_color) {
                    gb_pal.lock = Lock::GbcEnhanced;
                }
                rows.push_back(gb_pal);
            }
            rows.push_back(row(Id::ColorCorrection, RowKind::Segmented,
                               std::clamp(m.color_correction, 0,
                                          Common::AltCore::IsDs(m.core.kind) ? 2 : 1)));
            rows.push_back(row(Id::AsyncShaders, RowKind::Switch, 0, m.async_shaders));
            rows.push_back(row(Id::AccurateImageCopies, RowKind::Segmented, // accxfer, xfergpu
                               m.accurate_image_copies));
            rows.push_back(row(Id::ExperimentalHeader, RowKind::Header));
            if (HostShows(Id::HostGameType, m.core)) { // over the layers' rows or the 3D ones
                rows.push_back(row(Id::HostGameType, RowKind::Segmented,
                                   std::clamp(m.game_type, 0, 2)));
            }
            // AzaharVR: DS, GBA and Game Boy games
            Row layers = row(Id::LayerDepth, RowKind::Slider);
            const SliderRange lr = SliderFor(Id::LayerDepth);
            const float lv = std::clamp(static_cast<float>(m.layer_depth), lr.min, lr.max);
            layers.t = (lv - lr.min) / (lr.max - lr.min);
            layers.stops = static_cast<int>(Common::LayerDepth::kMaxLevel);
            layers.value = SliderText(Id::LayerDepth, lv);
            rows.push_back(layers);
            if (m.layer_depth > 0) { // drops down under it, as Match Bottom Screen's
                const bool diorama_on = m.stereo_style == 1;
                // Next-gen 3D (GB/GBC/GBA/DS): Flat Stereo vs Depth Layers
                Row style =
                    row(Id::StereoStyle, RowKind::Segmented, std::clamp(m.stereo_style, 0, 1));
                if (style.lock == Lock::None) {
                    style.lock = StereoStyleLock(m);
                }
                rows.push_back(style);
                Row ds3d = row(Id::Ds3dDepth, RowKind::Slider);
                const SliderRange dr = SliderFor(Id::Ds3dDepth);
                const float dv = std::clamp(static_cast<float>(m.ds_3d_depth), dr.min, dr.max);
                ds3d.t = (dv - dr.min) / (dr.max - dr.min);
                ds3d.value = SliderText(Id::Ds3dDepth, dv);
                rows.push_back(ds3d);
                if (!diorama_on) { // Flat Stereo's two pictures (the Diorama is drawn in 3D)
                    rows.push_back(ConvergenceRow(row, m.convergence));
                }
                if (!Is3ds(m.core)) {
                    Row hdepth = row(Id::HudDepth, RowKind::Slider);
                    const SliderRange hr = SliderFor(Id::HudDepth);
                    const float hv = std::clamp(static_cast<float>(m.hud_depth), hr.min, hr.max);
                    hdepth.t = (hv - hr.min) / (hr.max - hr.min);
                    hdepth.value = SliderText(Id::HudDepth, hv);
                    rows.push_back(hdepth);
                }
                rows.push_back(row(Id::DepthOn, RowKind::Segmented, std::clamp(m.depth_on, 0, 2)));
                rows.push_back(row(Id::DepthFollows, RowKind::Segmented, m.depth_by_slot ? 1 : 0));
                if (!diorama_on) {
                    rows.push_back(row(Id::DominantEye, RowKind::Segmented,
                                       std::clamp(m.dominant_eye, 0, 2)));
                } else {
                    rows.push_back(row(Id::DioramaVolume, RowKind::Segmented,
                                       std::clamp(m.diorama_volume, 0, 3)));
                    rows.push_back(row(Id::DioramaShadows, RowKind::Segmented,
                                       std::clamp(m.diorama_shadows, 0, 2)));
                    rows.push_back(row(Id::DioramaAutoDepth, RowKind::Segmented,
                                       std::clamp(m.diorama_auto_depth, 0, 1)));
                    rows.push_back(row(Id::GbaMapSplit, RowKind::Segmented,
                                       m.gba_map_split ? 1 : 0));
                }
                rows.push_back(row(Id::InvertDepth, RowKind::Switch, 0, m.invert_depth));
                if (!diorama_on) {
                    rows.push_back(
                        row(Id::DepthEdges, RowKind::Segmented, std::clamp(m.depth_edges, 0, 3)));
                }
                // AzaharVR passthrough: DS, GBA and Game Boy games: the backmost layer
                if (!Is3ds(m.core)) {
                    Row sky = row(Id::SeeThroughSky, RowKind::Switch, 0, m.see_through_sky);
                    if (sky.lock == Lock::None) {
                        sky.lock = SeeThroughSkyLock(m.passthrough_ok, m.background);
                    }
                    rows.push_back(sky);
                    if (diorama_on) { // only the Diorama draws it so far
                        rows.push_back(row(Id::StereoDebugTint, RowKind::Segmented,
                                           std::clamp(m.stereo_debug_tint, 0, 3)));
                    }
                }
            }
            // AzaharVR passthrough & Next-gen 3D: 3DS games (normal 3D, Synthetic 3D, HUD Depth),
            // and another emulator's games its core draws in 3D (Capabilities::has_stereo_3d)
            if (Is3ds(m.core) || m.core.has_stereo_3d) {
                rows.push_back(row(Id::Synthetic3d, RowKind::Segmented,
                                   std::clamp(m.synthetic_3d, 0, 2)));
                // AzaharFrame depth3d: right under 3D Conversion: with it Off, a game without 3D of
                // its own has no depth to set.
                Row depth = row(Id::Depth3d, RowKind::Slider);
                const SliderRange dr = SliderFor(Id::Depth3d);
                depth.t = (static_cast<float>(m.depth_3d) - dr.min) / (dr.max - dr.min);
                depth.value = SliderText(Id::Depth3d, static_cast<float>(m.depth_3d));
                rows.push_back(depth);
                if (m.synthetic_3d == 1 || m.synthetic_3d == 2) { // Z-Buffer 3D, Geometry 3D
                    rows.push_back(row(Id::HoloWindow, RowKind::Switch, 0, m.holo_window));
                }
                Row hdepth = row(Id::HudDepth, RowKind::Slider);
                const SliderRange hr = SliderFor(Id::HudDepth);
                const float hv = std::clamp(static_cast<float>(m.hud_depth), hr.min, hr.max);
                hdepth.t = (hv - hr.min) / (hr.max - hr.min);
                hdepth.value = SliderText(Id::HudDepth, hv);
                rows.push_back(hdepth);
                rows.push_back(ConvergenceRow(row, m.convergence));
                if (m.gaze_available) {
                    rows.push_back(row(Id::EyeTrackedConvergence, RowKind::Switch, 0,
                                       m.eye_tracked_convergence));
                    if (m.eye_tracked_convergence) {
                        Row sp = row(Id::EyeConvergenceSpeed, RowKind::Slider);
                        const SliderRange sr = SliderFor(Id::EyeConvergenceSpeed);
                        const float sv =
                            std::clamp(static_cast<float>(m.eye_convergence_speed), sr.min, sr.max);
                        sp.t = (sv - sr.min) / (sr.max - sr.min);
                        sp.value = SliderText(Id::EyeConvergenceSpeed, sv);
                        rows.push_back(sp);
                    }
                }
                Row czoom = row(Id::CameraZoom, RowKind::Slider);
                const SliderRange zr = SliderFor(Id::CameraZoom);
                const float zv = std::clamp(static_cast<float>(m.camera_zoom), zr.min, zr.max);
                czoom.t = (zv - zr.min) / (zr.max - zr.min);
                czoom.value = SliderText(Id::CameraZoom, zv);
                rows.push_back(czoom);
                // Another emulator's 3D games: which eye sees the picture unshifted (2D games
                // have theirs in the Layer Separation rows).
                if (!Is3ds(m.core)) {
                    rows.push_back(row(Id::DominantEye, RowKind::Segmented,
                                       std::clamp(m.dominant_eye, 0, 2)));
                }
                Row sky = row(Id::SeeThroughSky, RowKind::Switch, 0, m.see_through_sky);
                if (sky.lock == Lock::None) {
                    sky.lock = SeeThroughSkyLock(m.passthrough_ok, m.background);
                }
                rows.push_back(sky);
            }
            // AzaharFrame fixa: Motion Clarity in the Off and Wide modes (vr_motion_clarity_normal),
            // never locked: in the Full modes it does nothing (Immersive has their own row).
            {
                Row bfi = row(Id::MotionClarityNormal, RowKind::Switch, 0, m.motion_clarity_normal);
                if (m.bfi_uneven_hz > 0) { // AzaharFrame bfidr: a note, not a lock
                    bfi.value = Immersive::Names::NeedsRefreshNote(m.bfi_uneven_hz);
                }
                rows.push_back(bfi);
            }
            // AzaharFrame fixa: Match Bottom Screen Brightness drops down under it while it is on.
            if (m.motion_clarity_normal) {
                rows.push_back(row(Id::MatchBottomNormal, RowKind::Switch, 0, m.match_bottom));
            }
            return rows;
        }
        rows.push_back(
            row(Id::ImmersiveMode, RowKind::MenuButton, // AzaharFrame kiumode
                Immersive::Names::ModeIndexOf(static_cast<std::uint32_t>(m.immersive_mode))));
        // AzaharFrame kiuaim: Angel's Aim's own options are on its page; the link to it, under the
        // row that shows it (so choosing Angel's Aim moves nothing above the beam).
        if (AngelsAimRowsShown(m.mods.angels_aim.shown, m.immersive_mode)) {
            rows.push_back(row(Id::AngelsAimLink, RowKind::Link));
        }
        // AzaharFrame fovaxis: Fill View, once (a button; the values stay ordinary)
        rows.push_back(full(row(Id::FillView, RowKind::Button)));
        // AzaharFrame natural: World Scale, a slider over its stops (10% to 400%, the default
        // 100%), and Follow Screen Size.
        Row world = full(row(Id::WorldScale, RowKind::Slider));
        const SliderRange wr = SliderFor(Id::WorldScale);
        world.t = (static_cast<float>(m.world_scale_stop) - wr.min) / (wr.max - wr.min);
        // No tick marks: 33 stops would be a row of dots; it still snaps to them.
        world.value = SliderText(Id::WorldScale, static_cast<float>(m.world_scale_stop));
        rows.push_back(world);
        rows.push_back(full(row(Id::FollowScreen, RowKind::Switch, 0, m.follow_screen)));
        // AzaharFrame fovscale: Stretch | Field of View, over the scales it acts on
        rows.push_back(full(row(Id::ScaleMode, RowKind::Segmented, m.scale_mode)));
        // AzaharFrame kiu: Horizontal and Vertical Scale, -100 to +100 % around 0 (AzaharFrame
        // fov100; -30 to +30 % before). No tick marks: 40 stops would be a row of dots, as World
        // Scale's; it still snaps to them.
        // AzaharFrame fovaxis: past the caps against warping, "May Warp" under the label.
        const auto scale = [&](Id id, int value, bool warp) {
            Row r = full(row(id, RowKind::Slider));
            const SliderRange sr = SliderFor(id);
            const float v = std::clamp(static_cast<float>(value), sr.min, sr.max);
            r.t = (v - sr.min) / (sr.max - sr.min);
            r.value = SliderText(id, v);
            if (warp) {
                r.note = ::FrameXr::Immersive::Names::kMayWarp;
                r.note_warn = true;
            }
            rows.push_back(r);
        };
        scale(Id::ScaleX, m.scale_x, m.scale_x_warp);
        scale(Id::ScaleY, m.scale_y, m.scale_y_warp);
        // AzaharFrame fovaxis: Render Margin per axis (one row before), with Stretch only: the
        // two rows show under the scales while it is Stretch and are gone in Field of View (the
        // owner's rule), their values kept. Under the row that shows them, so a change of mode
        // moves nothing above the beam.
        if (m.scale_mode == 0) {
            for (const auto& [id, level] : {std::pair{Id::MarginX, m.margin_x},
                                            std::pair{Id::MarginY, m.margin_y}}) {
                Row r = full(row(id, RowKind::Slider));
                const SliderRange sr = SliderFor(id);
                const float v = std::clamp(static_cast<float>(level), sr.min, sr.max);
                r.t = (v - sr.min) / (sr.max - sr.min);
                r.stops = static_cast<int>(sr.max - sr.min);
                r.value = SliderText(id, v);
                rows.push_back(r);
            }
        }
        Row pullback = full(row(Id::CameraPullback, RowKind::Slider));
        const SliderRange pr = SliderFor(Id::CameraPullback);
        const float pv = std::clamp(static_cast<float>(m.camera_pullback), pr.min, pr.max);
        pullback.t = (pv - pr.min) / (pr.max - pr.min);
        pullback.value = SliderText(Id::CameraPullback, pv);
        rows.push_back(pullback);
        Row fov = full(row(Id::GameFov, RowKind::Slider));
        const SliderRange fr = SliderFor(Id::GameFov);
        fov.t = (static_cast<float>(m.game_fov) - fr.min) / (fr.max - fr.min);
        fov.value = SliderText(Id::GameFov, static_cast<float>(m.game_fov));
        rows.push_back(fov);
        // AzaharFrame depth, fovonce: Off | Set Once | Always
        rows.push_back(full(row(Id::MatchCamera, RowKind::Segmented, m.match_camera)));
        rows.push_back(row(Id::ExperimentalHeader, RowKind::Header));
        // AzaharFrame projdef: how the Primary screen is drawn in the Full modes, never locked;
        // while Motion Clarity is on here it takes the panel in the Full modes, and the row says
        // so there (elsewhere the screen is a panel anyway, Motion Clarity or not).
        {
            Row panel = row(Id::ScreenAsPanel, RowKind::Switch, 0, m.screen_as_panel);
            if (m.motion_clarity_immersive && m.immersive_mode >= 2) {
                panel.value = Immersive::Names::kScreenAsPanelNote;
            }
            rows.push_back(panel);
        }
        // AzaharFrame hudmove: HUD Spacing, 0 to 150 %, 100 the game's own (Experimental, never
        // locked: outside the Full modes it does nothing, and its tooltip says so).
        const bool spacing = HudSpacingRowsShown(
            AngelsAimRowsShown(m.mods.angels_aim.shown && m.mods.angels_aim.mapped,
                               m.immersive_mode),
            m.kiu_hud); // AzaharFrame kiu140
        for (const auto& [id, value] :
             {std::pair{Id::HudSpacingX, m.hud_spacing_x},
              std::pair{Id::HudSpacingY, m.hud_spacing_y}}) {
            if (!spacing) {
                continue;
            }
            Row r = row(id, RowKind::Slider);
            const SliderRange hr = SliderFor(id);
            const float v = std::clamp(static_cast<float>(value), hr.min, hr.max);
            r.t = (v - hr.min) / (hr.max - hr.min);
            r.value = SliderText(id, v);
            rows.push_back(r);
        }
        // AzaharFrame flash; fixa: Motion Clarity in the Full modes (vr_motion_clarity_immersive,
        // read alone), never locked: elsewhere it does nothing, and its tooltip says where it
        // works (the Graphics section has the Off and Wide modes' own).
        {
            Row bfi = row(Id::MotionClarity, RowKind::Switch, 0, m.motion_clarity_immersive);
            if (m.bfi_uneven_hz > 0) { // AzaharFrame bfidr: a note, not a lock
                bfi.value = Immersive::Names::NeedsRefreshNote(m.bfi_uneven_hz);
            }
            rows.push_back(bfi);
        }
        // AzaharFrame fixa: Match Bottom Screen Brightness drops down under it while it is on.
        if (m.motion_clarity_immersive) {
            rows.push_back(row(Id::MatchBottom, RowKind::Switch, 0, m.match_bottom));
        }
    }
    return rows;
}

std::vector<Row> RowsFor(Tab tab, const MenuModel& m,
                         SettingsSection section = SettingsSection::General) {
    std::vector<Row> rows = AllRowsFor(tab, m, section);
    std::erase_if(rows, [&m](const Row& r) { return !RowApplies(r.id, m.core); });
    // AzaharVR: a subheader with nothing under it goes (Experimental)
    for (std::size_t i = rows.size(); i-- > 0;) {
        if (rows[i].kind == RowKind::Header &&
            (i + 1 == rows.size() || rows[i + 1].kind == RowKind::Header)) {
            rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }
    return rows;
}

/// RowsFor as `page` draws them: the Graphics section's rows a host keeps behind a row
/// (HostRules::behind) are on that row's page, and the rows that open the pages end its list.
std::vector<Row> DrawnRows(Tab tab, const MenuModel& m, SettingsSection section, Page page) {
    std::vector<Row> rows = RowsFor(tab, m, section);
    if (tab != Tab::Settings || section != SettingsSection::Graphics || !HostHasPages()) {
        return rows;
    }
    std::vector<Row> links;
    if (RowOf(page) == Id::None) {
        for (const Id link : {Id::More3dSettings, Id::PictureSettings, Id::PerformanceSettings}) {
            bool any = false;
            for (const Row& r : rows) {
                any |= HostBehind(r.id, m.core) == link;
            }
            if (any) { // a page with nothing on it has no row
                Row r{link, RowKind::Link};
                const std::size_t own =
                    GameValueRows(m, tab, section, ModsSegment::Mods, PageOf(link)).size();
                if (own > 0) {
                    r.value = GameValueCount(own);
                }
                links.push_back(r);
            }
        }
    }
    std::erase_if(rows, [&](const Row& r) { return HostBehind(r.id, m.core) != RowOf(page); });
    rows.insert(rows.end(), links.begin(), links.end());
    return rows;
}

} // namespace

bool ControlsSectionShown(ControlsSection section, const CoreCaps& core) {
    switch (section) {
    case ControlsSection::Pointing:
        return RowApplies(Id::TouchpadTouch, core);
    case ControlsSection::Motion:
        return RowApplies(Id::MotionControls, core) || RowApplies(Id::GyroAim, core);
    default:
        return section == ControlsSection::Buttons;
    }
}

bool SectionShown(SettingsSection section, const MenuModel& model) {
    return (Is3ds(model.core) && section != SettingsSection::Console) ||
           !RowsFor(Tab::Settings, model, section).empty();
}

SettingsSection OpeningSection(SettingsSection section, const MenuModel& model, bool new_console) {
    if (new_console && SectionShown(SettingsSection::Console, model)) {
        return SettingsSection::Console;
    }
    return SectionShown(section, model) ? section : SettingsSection::General;
}

std::vector<Id> RowIds(Tab tab, const MenuModel& model, SettingsSection section) {
    std::vector<Id> ids;
    for (const Row& r : RowsFor(tab, model, section)) {
        ids.push_back(r.id);
    }
    return ids;
}

std::vector<Id> DrawnRowIds(const MenuModel& model, Page page) {
    std::vector<Id> ids;
    for (const Row& r : DrawnRows(Tab::Settings, model, SettingsSection::Graphics, page)) {
        ids.push_back(r.id);
    }
    return ids;
}

int RowsBefore(Id id, SettingsSection section, const MenuModel& model) {
    const std::vector<Row> rows = RowsFor(Tab::Settings, model, section);
    const auto it =
        std::find_if(rows.begin(), rows.end(), [id](const Row& r) { return r.id == id; });
    return static_cast<int>(it - rows.begin());
}

// AzaharFrame autosave
SettingsSection SectionOf(Id id) {
    if (OptionOf(id)) { // what draws the Secondary Screen
        return SettingsSection::Console;
    }
    switch (id) {
    case Id::Depth3d:
    case Id::InternalResolution:
    case Id::DynamicResolution:
    case Id::TextureFilter:
    case Id::LayerDepth: // AzaharVR
    case Id::Ds3dDepth:
    case Id::InvertDepth:
    case Id::DepthEdges:
    case Id::DepthOn:
    case Id::DepthFollows:
    case Id::HostGameType:
    case Id::StereoStyle:
    case Id::DominantEye:
    case Id::DioramaVolume:
    case Id::DioramaShadows:
    case Id::DioramaAutoDepth:
    case Id::HudDepth:
    case Id::Convergence:
    case Id::EyeTrackedConvergence:
    case Id::HoloWindow:
    case Id::EyeConvergenceSpeed:
    case Id::StereoDebugTint:
    case Id::Synthetic3d:
    case Id::CameraZoom:
    case Id::Shader:
    case Id::BrowseShader:
    case Id::ShaderStrength:
    case Id::CrtCurvature:
    case Id::ShaderSecondary:
    case Id::SuperResolution:
    case Id::SuperResolutionSharpness:
    case Id::MetaSuperResolution:
    case Id::FrameGen:
    case Id::FrameGenFlow:
    case Id::ImportLosslessDll:
    case Id::OptimizePreset:
    case Id::DioramaShader:
    case Id::ColorCorrection:
    case Id::GbPalette:
    case Id::GbaMapSplit:
    case Id::AccurateImageCopies: // AzaharFrame accxfer
    case Id::AsyncShaders:
    case Id::MotionClarityNormal: // AzaharFrame fixa
    case Id::MatchBottomNormal:
    case Id::SeeThroughSky: // AzaharVR passthrough
    case Id::RefreshRate:
    case Id::FoveatedRendering: // AzaharVR foveation
    case Id::FoveationInnerRadius:
    case Id::FoveationMiddleRadius:
    case Id::FoveationMiddleRate:
    case Id::FoveationOuterRate:
    case Id::More3dSettings:
    case Id::PictureSettings:
    case Id::PerformanceSettings:
        return SettingsSection::Graphics;
    case Id::ImmersiveMode:
    case Id::AngelsAimLink: // AzaharFrame kiuaim
    case Id::MarginX: // AzaharFrame fovaxis
    case Id::MarginY:
    case Id::GameFov:
    case Id::CameraPullback:
    case Id::MatchCamera:
    case Id::ScaleX:
    case Id::ScaleY:
    case Id::ScaleMode: // AzaharFrame fovscale
    case Id::FillView:  // AzaharFrame fovaxis
    case Id::HudSpacingX: // AzaharFrame hudmove
    case Id::HudSpacingY:
    case Id::WorldScale:
    case Id::FollowScreen: // AzaharFrame natural
    case Id::MotionClarity: // AzaharFrame flash
    case Id::MatchBottom:   // AzaharFrame fixa
    case Id::ScreenAsPanel:
    case Id::KiuBottomScreen: // AzaharFrame kiutoggles, kiu131
    case Id::KiuBottomSize:
    case Id::WristScreenSize: // AzaharVR
    case Id::KiuBottomOpacity:
    case Id::WristScreenOpacity: // AzaharVR
    case Id::KiuBottomReset:
    case Id::KiuWristAngle: // AzaharFrame kiu140
    case Id::WristScreenAngle: // AzaharVR
    case Id::KiuWristAlong: // AzaharFrame kiu140
    case Id::WristScreenAlong: // AzaharVR
    case Id::KiuCutscenes: // AzaharFrame kiu140
    case Id::KiuHud: // AzaharFrame kiu140
    case Id::KiuHudSize: // AzaharFrame kiu140
    case Id::KiuHudOpacity: // AzaharFrame kiuhs3a
    case Id::KiuArm: // AzaharFrame kiu140
    case Id::KiuHudLinked: // AzaharFrame kiu140
    case Id::KiuHudAcross: // AzaharFrame kiu140
    case Id::KiuHudHeight: // AzaharFrame kiu140
    case Id::KiuBarAcross: // AzaharFrame kiu140
    case Id::KiuBarHeight: // AzaharFrame kiu140
    case Id::KiuScoreAcross: // AzaharFrame kiu140
    case Id::KiuScoreHeight: // AzaharFrame kiu140
    case Id::KiuSubtitleHeight: // AzaharFrame kiu140
    case Id::KiuPowerMenu: // AzaharFrame kiuaim
    case Id::KiuPowerMenuAcross:
    case Id::KiuPowerMenuHeight:
    case Id::KiuPowerMenuOpacity:
    case Id::KiuSubtitleSize: // AzaharFrame kiu140
    case Id::KiuStickClick: // AzaharFrame kiucam
    case Id::Kiu60Fps: // AzaharFrame kiu60
    case Id::Pd3dsCamera:
    case Id::Pd3dsZoom:
    case Id::Pd3dsCompanion:
    case Id::Pd3dsCompanionLocation:
    case Id::PdCompanionFlat:
    case Id::KiuHideOffHand: // AzaharFrame kiuhands
    case Id::KiuTalkPortraits: // AzaharFrame kiuaim
    case Id::KiuBottomHudHeader: // AzaharFrame kiuhud2
    case Id::KiuBottomHudHearts:
    case Id::KiuBottomHudItems:
    case Id::KiuBottomHudPopup:
    case Id::KiuTalkPortraitsOpacity:
    case Id::KiuPortraitsLinked:
    case Id::KiuPortraitsAcross:
    case Id::KiuPortraitsHeight:
    case Id::KiuReticleSize:
    case Id::KiuMarkerSize: // AzaharVR
    case Id::KiuOverShoulder:
    case Id::KiuPitOpacity: // AzaharFrame kiu133
    case Id::KiuSnapTurn:
        return SettingsSection::Immersive;
    case Id::CoreHeader: // AzaharVR
    case Id::GbaSolarLevel:
    case Id::DsMicBlow:
    case Id::DsLidToggle:
    case Id::SecondScreen:
    case Id::AllowGameEditing:
    case Id::GbaDsHeader:
    case Id::PokeDaisyHeader:
    case Id::PokeHudUpscaling:
    case Id::DsTouchEnabled:
    case Id::DsPrimaryScreen: // AzaharVR ds-follow3d
    case Id::DsConsoleMode:
    case Id::ImportSave:
    case Id::HostConsoleButton:
        return SettingsSection::Console;
    default:
        return SettingsSection::General;
    }
}

bool PerGameSetting(Id id) {
    switch (id) {
    case Id::Background: // AzaharVR passthrough: per game too
    case Id::KeyColor:
    case Id::SeeThroughSky: // AzaharVR passthrough
    case Id::HideBottomScreen:
    case Id::GazeDimSecondary:
    case Id::GazeDimAmount:
    case Id::ScreenLayout:
    case Id::FreeScreenPosition:
    case Id::SecondaryScreenSize:
    case Id::ScreenCurve: // AzaharVR: per game too
    case Id::ScreenShape:
    case Id::ImmersiveMode:
    case Id::MarginX: // AzaharFrame fovaxis
    case Id::MarginY:
    case Id::GameFov:
    case Id::CameraPullback:
    case Id::MatchCamera: // AzaharFrame depth
    case Id::ScaleX:
    case Id::ScaleY:
    case Id::ScaleMode: // AzaharFrame fovscale
    case Id::HudSpacingX: // AzaharFrame hudmove
    case Id::HudSpacingY:
    case Id::WorldScale:
    case Id::FollowScreen: // AzaharFrame natural
    case Id::MotionClarity: // AzaharFrame flash
    case Id::MotionClarityNormal: // AzaharFrame fixa
    case Id::MatchBottom:
    case Id::MatchBottomNormal:
    case Id::ScreenAsPanel:
    case Id::RefreshRate: // AzaharVR
    case Id::FoveatedRendering: // AzaharVR foveation
    case Id::FoveationInnerRadius:
    case Id::FoveationMiddleRadius:
    case Id::FoveationMiddleRate:
    case Id::FoveationOuterRate:
    case Id::ShowControllers:    // 1.2.0 RC2 (the owner): per game, e.g. on for Kid Icarus
    case Id::ControllersInFront: // and its weapon, off in another game
    case Id::Depth3d: // AzaharFrame depth3d
    case Id::InternalResolution: // AzaharFrame menuux: Azahar's own per-game settings
    case Id::TextureFilter:
    case Id::AccurateImageCopies: // AzaharFrame accxfer
    case Id::AsyncShaders:
    case Id::FastForwardAudio: // AzaharFrame ffaudio
    case Id::Autosave: // AzaharFrame autosave: the Saves rows (General's only per-game ones)
    case Id::AutosaveEvery:
    case Id::AutosaveKeep:
    case Id::TouchpadTouch: // AzaharFrame reticle: the Controls tab's rows
    case Id::BottomScreenReticle:
    case Id::ReticleSpeed:
    case Id::ReticleAtEdge:
    case Id::ReticleCenter: // AzaharFrame fixes7
    case Id::ReticleStick:
    case Id::ReticleEdgeCStick: // AzaharFrame kiu
    case Id::PcFaceButtons:     // AzaharVR: per game (Alternate for a game like Super Mario 3D Land)
    case Id::MotionControls:    // AzaharFrame kiu: per game too (a Controls preset gives it)
    case Id::GyroAim:           // AzaharFrame kiugyro
    case Id::GyroSensitivity:
    case Id::TurnZone:
    case Id::TurnSpeed:
    case Id::TurnSpeedVertical: // AzaharFrame fixa
    case Id::Recoil:
    case Id::WeaponInHand: // AzaharFrame kiuguns
    case Id::LaserSight:
    case Id::MuzzleFlash: // AzaharFrame kiuflash
    case Id::Projectiles:
    case Id::ProjectileSize:
    case Id::ProjectileSpeed:
    case Id::RecoilCharged: // AzaharFrame kiufix
    case Id::RecoilRapid:
    case Id::WeaponSize:
    case Id::WeaponScale:
    case Id::KeepOnScreen: // AzaharFrame kiuaim3
    case Id::GripFreesAim:
    case Id::TurnZoneFrom:
    case Id::WeaponOpacity: // AzaharFrame kiuopacity
    case Id::ProjectileOpacity:
    case Id::MuzzleFlashSize: // AzaharFrame kiuweap2
    case Id::TriggerLayout:   // AzaharFrame kiufire
    case Id::KiuBottomScreen: // AzaharFrame kiutoggles, kiu131
    case Id::KiuBottomSize:
    case Id::WristScreenSize: // AzaharVR
    case Id::KiuBottomOpacity:
    case Id::WristScreenOpacity: // AzaharVR
    case Id::KiuWristAngle: // AzaharFrame kiu140
    case Id::WristScreenAngle: // AzaharVR
    case Id::KiuWristAlong: // AzaharFrame kiu140
    case Id::WristScreenAlong: // AzaharVR
    case Id::KiuCutscenes: // AzaharFrame kiu140
    case Id::KiuHud: // AzaharFrame kiu140
    case Id::KiuHudSize: // AzaharFrame kiu140
    case Id::KiuHudOpacity: // AzaharFrame kiuhs3a
    case Id::KiuArm: // AzaharFrame kiu140
    case Id::KiuHudLinked: // AzaharFrame kiu140
    case Id::KiuHudAcross: // AzaharFrame kiu140
    case Id::KiuHudHeight: // AzaharFrame kiu140
    case Id::KiuBarAcross: // AzaharFrame kiu140
    case Id::KiuBarHeight: // AzaharFrame kiu140
    case Id::KiuScoreAcross: // AzaharFrame kiu140
    case Id::KiuScoreHeight: // AzaharFrame kiu140
    case Id::KiuSubtitleHeight: // AzaharFrame kiu140
    case Id::KiuPowerMenu: // AzaharFrame kiuaim
    case Id::KiuPowerMenuAcross:
    case Id::KiuPowerMenuHeight:
    case Id::KiuPowerMenuOpacity:
    case Id::KiuSubtitleSize: // AzaharFrame kiu140
    case Id::KiuStickClick: // AzaharFrame kiucam
    case Id::Kiu60Fps: // AzaharFrame kiu60
    case Id::Pd3dsCamera:
    case Id::Pd3dsZoom:
    case Id::Pd3dsCompanion:
    case Id::Pd3dsCompanionLocation:
    case Id::PdCompanionFlat:
    case Id::PokeHudUpscaling:
    case Id::KiuHideOffHand: // AzaharFrame kiuhands
    case Id::KiuTalkPortraits: // AzaharFrame kiuaim
    case Id::KiuBottomHudHearts: // AzaharFrame kiuhud2
    case Id::KiuBottomHudItems:
    case Id::KiuBottomHudPopup:
    case Id::KiuTalkPortraitsOpacity:
    case Id::KiuPortraitsLinked:
    case Id::KiuPortraitsAcross:
    case Id::KiuPortraitsHeight:
    case Id::KiuReticleSize:
    case Id::KiuMarkerSize: // AzaharVR
    case Id::KiuOverShoulder:
    case Id::KiuPitOpacity: // AzaharFrame kiu133
    case Id::KiuSnapTurn:
    case Id::DsConsoleMode: // AzaharVR: DS and GBA games
    case Id::DsTouchEnabled:
    case Id::DsScreenRotation:
    case Id::DsPrimaryScreen: // AzaharVR ds-follow3d
    case Id::GbaSolarLevel:
    case Id::SecondScreen:
    case Id::AllowGameEditing:
    case Id::RotatePages:
    case Id::MapRefresh:
    case Id::ScreenGap:
    case Id::LayerDepth:
    case Id::Ds3dDepth:
    case Id::InvertDepth:
    case Id::DepthEdges:
    case Id::DepthOn:
    case Id::DepthFollows:
    case Id::HostGameType:
    case Id::StereoStyle:
    case Id::DominantEye:
    case Id::DioramaVolume:
    case Id::DioramaShadows:
    case Id::DioramaAutoDepth:
    case Id::HudDepth:
    case Id::Convergence:
    case Id::EyeTrackedConvergence:
    case Id::HoloWindow:
    case Id::EyeConvergenceSpeed:
    case Id::StereoDebugTint:
    case Id::Synthetic3d:
    case Id::CameraZoom:
    case Id::Shader:
    case Id::ShaderStrength:
    case Id::CrtCurvature:
    case Id::ShaderSecondary:
    case Id::SuperResolution:
    case Id::SuperResolutionSharpness:
    case Id::MetaSuperResolution:
    case Id::FrameGen:
    case Id::FrameGenFlow:
    case Id::DioramaShader:
    case Id::ColorCorrection:
    case Id::GbPalette:
    case Id::GbaMapSplit:
        return true;
    default:
        return false;
    }
}

// AzaharFrame kiuweap2: the prompt when Aiming is turned on (angels_aim_tab.h's strings).
ModsDialog AngelsIntroDialog(const MenuModel& m) {
    ModsDialog d;
    d.kind = ModsDialogKind::Notice;
    d.mod = kAngelsIntroTitle;
    d.other = kAngelsIntroBody;
    const auto state = [](bool on) { return std::string(on ? "On" : "Off"); };
    d.rows = {{LabelFor(Id::WeaponInHand), state(m.weapon_in_hand)},
              {LabelFor(Id::MuzzleFlash), state(m.weapon_in_hand && m.muzzle_flash)},
              {LabelFor(Id::Projectiles), state(m.weapon_in_hand && m.projectiles)},
              {LabelFor(Id::Recoil), state(m.recoil)},
              {LabelFor(Id::LaserSight), state(m.laser_sight)}};
    d.confirm = kAngelsIntroOk;
    d.extra = kAngelsIntroControls;
    return d;
}

// AzaharFrame reticle
const std::vector<Id>& ControlsScopeRows() {
    // AzaharFrame kiufix: and Aiming's rows, moved here from Settings, General. AzaharFrame
    // kiuaim: those that act in any game; the Kid Icarus: Uprising ones are the Angel's Aim
    // page's (AimScopeRows). AzaharVR: and the Buttons section's and Motion's first (Face Buttons
    // is global).
    static const std::vector<Id> kRows{
        Id::ShowControllers, Id::ControllersInFront, Id::MotionControls,
        Id::TouchpadTouch, Id::BottomScreenReticle, Id::ReticleSpeed, Id::ReticleAtEdge,
        Id::ReticleCenter, Id::ReticleStick,        Id::GyroAim,      Id::GyroSensitivity,
        Id::Recoil,        Id::RecoilCharged,       Id::RecoilRapid,  Id::LaserSight,
        Id::KeepOnScreen,  Id::GripFreesAim};
    return kRows;
}

// AzaharFrame kiurows: each by its code in controls.cpp, input_bridge.cpp and kiu_probe.cpp.
bool KiuOnlyControlsRow(Id id) {
    switch (id) {
    case Id::WeaponInHand: // weapon_on needs Kiu::IsKidIcarus
    case Id::WeaponOpacity:
    case Id::WeaponSize:
    case Id::WeaponScale:
    case Id::MuzzleFlash: // flash and projectiles read Kid Icarus: Uprising's shots record
    case Id::MuzzleFlashSize:
    case Id::Projectiles:
    case Id::ProjectileOpacity:
    case Id::ProjectileSize:
    case Id::ProjectileSpeed:
    case Id::TurnZone: // published to kiu_probe (the game's reticle) and Kiu::Turn only
    case Id::TurnZoneFrom:
    case Id::TurnSpeed:
    case Id::TurnSpeedVertical:
    case Id::CalibrateAim: // Check Aim reads the game's reticle (Kiu::LastReading)
    case Id::TriggerLayout: // AzaharFrame kiufire
        return true;
    default:
        return false;
    }
}

// AzaharFrame kiu132: Aiming's rows (they were built in DrawControls).
std::vector<Id> AimingRows(const MenuModel& model) {
    std::vector<Id> aim_rows{Id::GyroAim, Id::GyroSensitivity};
    if (model.gyro_aim != 0) {
        if (model.mods.angels_aim.shown) { // AzaharFrame kiufire: Kid Icarus: Uprising only
            aim_rows.push_back(Id::TriggerLayout);
        }
        aim_rows.push_back(Id::Recoil);
        if (model.recoil) {
            aim_rows.push_back(Id::RecoilCharged);
            aim_rows.push_back(Id::RecoilRapid);
        }
        aim_rows.push_back(Id::WeaponInHand);
        if (model.weapon_in_hand) {
            aim_rows.push_back(Id::WeaponOpacity); // AzaharFrame kiuopacity: first, under it
            aim_rows.push_back(Id::WeaponSize);
            aim_rows.push_back(Id::WeaponScale);
            aim_rows.push_back(Id::MuzzleFlash); // AzaharFrame kiuflash
            if (model.muzzle_flash) {
                aim_rows.push_back(Id::MuzzleFlashSize); // AzaharFrame kiuweap2: under it
            }
            aim_rows.push_back(Id::Projectiles);
            if (model.projectiles) {
                aim_rows.push_back(Id::ProjectileOpacity); // AzaharFrame kiuopacity
                aim_rows.push_back(Id::ProjectileSize);
                aim_rows.push_back(Id::ProjectileSpeed);
            }
        }
        if (model.gyro_aim == 2) {
            aim_rows.push_back(Id::LaserSight);
            aim_rows.push_back(Id::KeepOnScreen); // AzaharFrame kiuaim3
            aim_rows.push_back(Id::GripFreesAim);
            aim_rows.push_back(Id::TurnZoneFrom);
            aim_rows.push_back(Id::TurnZone);
            aim_rows.push_back(Id::TurnSpeed);
            aim_rows.push_back(Id::TurnSpeedVertical); // AzaharFrame fixa
            aim_rows.push_back(Id::CalibrateAim);
        }
    }
    if (!model.mods.angels_aim.shown) { // AzaharFrame kiurows
        aim_rows.erase(std::remove_if(aim_rows.begin(), aim_rows.end(), KiuOnlyControlsRow),
                       aim_rows.end());
    }
    return aim_rows;
}

std::vector<Id> ControlsAimingRows(const MenuModel& model) { // AzaharFrame kiuaim
    std::vector<Id> rows = AimingRows(model);
    rows.erase(std::remove_if(rows.begin(), rows.end(), KiuOnlyControlsRow), rows.end());
    return rows;
}

std::vector<Id> AngelsAimFirstPersonRows(const MenuModel& m) {
    std::vector<Id> rows;
    if (!AngelsAimRowsShown(m.mods.angels_aim.shown && m.mods.angels_aim.mapped,
                            m.immersive_mode)) {
        return rows;
    }
    // AzaharFrame kiu131: Bottom Screen and, while it is not Off, its size and opacity;
    // Persistent's place reset under them.
    rows.push_back(Id::KiuBottomScreen);
    if (m.kiu_bottom_screen != 0) {
        rows.push_back(Id::KiuBottomSize);
        rows.push_back(Id::KiuBottomOpacity);
    } else { // AzaharFrame kiuhud2: Off: its pieces under the HUD (kiu_hud2.h)
        rows.push_back(Id::KiuBottomHudHeader);
        rows.push_back(Id::KiuBottomHudHearts);
        rows.push_back(Id::KiuBottomHudItems);
        rows.push_back(Id::KiuBottomHudPopup);
    }
    if (m.kiu_bottom_screen == 1) {
        rows.push_back(Id::KiuBottomReset);
    }
    rows.push_back(Id::KiuOverShoulder);
    if (m.kiu_view != 0) { // AzaharFrame kiu133: the views from outside Pit
        rows.push_back(Id::KiuPitOpacity);
    }
    rows.push_back(Id::KiuSnapTurn);
    if (m.kiu_bottom_screen == 2) { // AzaharFrame kiu140
        rows.push_back(Id::KiuWristAngle);
    }
    if (m.kiu_bottom_screen == 2) { // AzaharFrame kiu140
        rows.push_back(Id::KiuWristAlong);
    }
    rows.push_back(Id::KiuCutscenes);
    rows.push_back(Id::KiuHud);
    if (m.kiu_hud != 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuHudSize);
        rows.push_back(Id::KiuHudOpacity); // AzaharFrame kiuhs3a
    }
    if (kPitArmOffered) {
        rows.push_back(Id::KiuArm);
    }
    if (m.kiu_hud != 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuHudLinked);
    }
    if (m.kiu_hud != 0 && m.kiu_hud_linked != 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuHudAcross);
    }
    if (m.kiu_hud != 0 && m.kiu_hud_linked != 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuHudHeight);
    }
    if (m.kiu_hud != 0 && m.kiu_hud_linked == 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuBarAcross);
    }
    if (m.kiu_hud != 0 && m.kiu_hud_linked == 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuBarHeight);
    }
    if (m.kiu_hud != 0 && m.kiu_hud_linked == 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuScoreAcross);
    }
    if (m.kiu_hud != 0 && m.kiu_hud_linked == 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuScoreHeight);
    }
    if (m.kiu_hud != 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuSubtitleHeight);
    }
    if (m.kiu_hud != 0) { // AzaharFrame kiu140
        rows.push_back(Id::KiuSubtitleSize);
    }
    rows.push_back(Id::KiuPowerMenu); // AzaharFrame kiuaim
    if (m.kiu_power_menu >= 2) { // on the HUD, not the hand
        rows.push_back(Id::KiuPowerMenuAcross);
        rows.push_back(Id::KiuPowerMenuHeight);
    }
    if (m.kiu_power_menu != 0) {
        rows.push_back(Id::KiuPowerMenuOpacity);
    }
    rows.push_back(Id::KiuStickClick); // AzaharFrame kiucam
    rows.push_back(Id::Kiu60Fps); // AzaharFrame kiu60
    rows.push_back(Id::KiuHideOffHand);
    rows.push_back(Id::KiuTalkPortraits); // AzaharFrame kiuaim
    if (m.kiu_talk_portraits != 0) {
        rows.push_back(Id::KiuTalkPortraitsOpacity);
        // Linked is with Subtitle Height, which there is with HUD: In View.
        if (m.kiu_hud != 0) {
            rows.push_back(Id::KiuPortraitsLinked);
        }
        if (m.kiu_hud == 0 || m.kiu_portraits_linked == 0) {
            rows.push_back(Id::KiuPortraitsAcross);
            rows.push_back(Id::KiuPortraitsHeight);
        }
    }
    rows.push_back(Id::KiuReticleSize);
    rows.push_back(Id::KiuMarkerSize); // AzaharVR
    return rows;
}

int RecommendedModeIndex(const MenuModel& model) {
    return model.mods.angels_aim.recommended && model.scope == 1
               ? Immersive::Names::ModeIndexOf(Immersive::Names::kModeStoredAngelsAim)
               : -1;
}

// AzaharFrame useglobal; reticle: any tab with the scope control
std::vector<Id> GameValueRows(const MenuModel& model, Tab tab, SettingsSection section,
                              ModsSegment mods_segment, Page page) {
    std::vector<Id> ids;
    const auto add = [&](Id id) {
        if (PerGameSetting(id) && model.game_value[static_cast<std::size_t>(id)] &&
            RowApplies(id, model.core)) {
            ids.push_back(id);
        }
    };
    if (tab == Tab::Controls) {
        for (const Id id : ControlsScopeRows()) {
            add(id);
        }
    } else if (tab == Tab::Mods) {
        if (mods_segment == ModsSegment::PokeDaisy) {
            for (const Id id : {Id::Pd3dsCamera, Id::Pd3dsZoom, Id::Pd3dsCompanion,
                                Id::Pd3dsCompanionLocation, Id::PdCompanionFlat,
                                Id::PokeHudUpscaling}) {
                add(id);
            }
        } else { // AzaharFrame kiu132: the Angel's Aim page's
            for (const Id id : AimScopeRows(model)) {
                add(id);
            }
        }
    } else if (tab == Tab::Settings || tab == Tab::Position) {
        const Id behind = tab == Tab::Settings && section == SettingsSection::Graphics
                              ? RowOf(page)
                              : Id::None;
        for (const Row& r : RowsFor(tab, model, section)) {
            if (behind == Id::None || HostBehind(r.id, model.core) == behind) {
                add(r.id);
            }
        }
    }
    return ids;
}

std::string GameValueCount(std::size_t n) {
    if (n == 0) {
        return "No Per-Game Values Set";
    }
    return std::to_string(n) + (n == 1 ? " Per-Game Value Set" : " Per-Game Values Set");
}

const std::vector<std::string>& OptionsFor(Id id) {
    static const std::vector<std::string> kNone;
    static const std::vector<std::string> kShape{"3DS (5:3)",       "Widescreen (16:9)",
                                                 "Ultrawide (21:9)", "Standard (4:3)",
                                                 "3:2",             "16:10",
                                                 "Automatic"}; // AzaharFrame fixes7
    static const std::vector<std::string> kCurve{"Off", "15°", "30°", "45°",
                                                "60°", "75°", "90°"};
    static const std::vector<std::string> kLayout{"Stacked", "Side by Side", "Wrist"};
    static const std::vector<std::string> kMove{"Off", "Secondary", "Both"};
    static const std::vector<std::string> kTouchpad{"Tap for Input", "Click for Input"}; // menuux
    static const std::vector<std::string> kReticle{"Off", "Left Controller", "Right Controller",
                                                   "Headset"}; // AzaharFrame input2: Headset
    static const std::vector<std::string> kAtEdge{"Follow", "Snap to Middle"};
    static const std::vector<std::string> kMouseMode{"Secondary Screen", "Pointer"}; // padsui
    static const std::vector<std::string> kStatsAt{"In Front", "On Wrist"}; // statspos
    static const std::vector<std::string> kPage{"In Game", WindowName()};
    static const std::vector<std::string> kControlsSections{"Buttons", "Pointing", "Motion"};
    static const std::vector<std::string> kModsSegments{"Cheats", "Mods", "Textures"}; // cheatstab
    static const std::vector<std::string> kScope{"Global", "Per-Game"};
    static const std::vector<std::string> kSections{"General", "Graphics", "Immersive", // autosave
                                                    LabelFor(Id::CoreHeader)};
    static const std::vector<std::string> kBackground{"Black", "Passthrough", "Chroma Key"};
    static const std::vector<std::string> kKeyColor{"Green", "Blue", "Magenta"}; // AzaharVR
    // AzaharFrame ctrlfront: vr_controllers_in_front's values in order, worded as Detach
    // Screens (kMove) with Primary added
    static const std::vector<std::string> kControllersInFront{"Off", "Primary", "Secondary", "Both"};
    static const std::vector<std::string> kFace{"By Position (Nintendo)", "By Label (Xbox)"};
    static const std::vector<std::string> kPcFace{"By Label", "By Position", "Alternate"}; // AzaharVR
    static const std::vector<std::string> kMotion{"Off", "Right Controller", "Left Controller", "Headset"};
    // AzaharFrame kiugyro: Aiming, in the shown order (AimingValueAt gives the stored value)
    static const std::vector<std::string> kGyroAim{"Off", "Direct Aim", "Gyro Aim"};
    static const std::vector<std::string> kScale{"100%", "150%", "200%"};
    // AzaharFrame kiumode: the names' list (AzaharFrame kiurows: Angel's Aim in every game's)
    static const std::vector<std::string> kMode{Immersive::Names::kModeChoices.begin(),
                                                Immersive::Names::kModeChoices.end()};
    static const std::vector<std::string> kWider{"Off", "1.1x", "1.2x", "1.3x", "1.4x"};
    // AzaharFrame menuux
    static const std::vector<std::string> kResolution{
        "1x (400x240)",   "2x (800x480)",   "3x (1200x720)",  "4x (1600x960)",
        "5x (2000x1200)", "6x (2400x1440)", "7x (2800x1680)", "8x (3200x1920)"};
    static const std::vector<std::string> kTexFilter{"None", "Bicubic", "ScaleForce", "xBRZ",
                                                     "MMPX"};
    static const std::vector<std::string> kFastForward{"150%", "200%", "300%", "400%"};
    static const std::vector<std::string> kFastForwardAudio{"Sped Up", "Normal Pitch", "Normal Speed (Experimental)", "Muted"};
    static const std::vector<std::string> kImageCopies{"Off", "Automatic", "On"}; // xfergpu
    static const std::vector<std::string> kMatchCamera{"Off", "Once", "Always"}; // fovonce
    static const std::vector<std::string> kScaleMode{
        ::FrameXr::Immersive::Names::kScaleStretch,
        ::FrameXr::Immersive::Names::kScaleFieldOfView}; // fovscale
    static_assert(kMaxResolution == 8 && kTextureFilters.size() == 5 &&
                  kFastForwardSpeeds.size() == 4);
    switch (id) {
    case Id::InternalResolution:
        return kResolution;
    case Id::TextureFilter:
        return kTexFilter;
    case Id::FastForwardSpeed:
        return kFastForward;
    case Id::FastForwardAudio:
        return kFastForwardAudio;
    case Id::AccurateImageCopies: // AzaharFrame xfergpu
        return kImageCopies;
    case Id::MatchCamera: // AzaharFrame fovonce
        return kMatchCamera;
    case Id::ScaleMode: // AzaharFrame fovscale
        return kScaleMode;
    case Id::ScreenShape:
        return kShape;
    case Id::ScreenCurve:
        return kCurve;
    case Id::ScreenLayout:
        return kLayout;
    case Id::MoveScreens:
        return kMove;
    case Id::TouchpadTouch:
        return kTouchpad;
    case Id::BottomScreenReticle: // AzaharFrame mouse
        return kReticle;
    case Id::ReticleAtEdge:
        return kAtEdge;
    case Id::MouseMode:
        return kMouseMode;
    case Id::StatsPosition:
        return kStatsAt;
    case Id::ControlsPage:
        return kPage;
    case Id::ControlsSection:
        return kControlsSections;
    case Id::ModsSegment:
        return kModsSegments;
    case Id::Scope:
        return kScope;
    case Id::SettingsSection: // AzaharFrame autosave
        return kSections;
    case Id::Background:
        return kBackground;
    case Id::KeyColor: // AzaharVR passthrough
        return kKeyColor;
    case Id::ControllersInFront: // AzaharFrame ctrlfront
        return kControllersInFront;
    case Id::FaceButtons:
        return kFace;
    case Id::PcFaceButtons: // AzaharVR
        return kPcFace;
    case Id::ControllerType: { // AzaharVR pchelp
        static const std::vector<std::string> kControllers(Input::kControllerTypeNames.begin(),
                                                           Input::kControllerTypeNames.end());
        return kControllers;
    }
    case Id::MotionControls:
        return kMotion;
    case Id::GyroAim: // AzaharFrame kiugyro
        return kGyroAim;
    case Id::WeaponSize: { // AzaharFrame kiufix
        static const std::vector<std::string> kWeaponSize{"Game Size", "Hand Size"};
        return kWeaponSize;
    }
    case Id::GripFreesAim: { // AzaharFrame kiuaim3
        static const std::vector<std::string> kGrip{"Hold", "Toggle"};
        return kGrip;
    }
    case Id::TurnZoneFrom: {
        static const std::vector<std::string> kFrom{"Screen Edge", "Aim Box"};
        return kFrom;
    }
    case Id::TriggerLayout: { // AzaharFrame kiufire: shown Fire and Power, Original (stored 1, 0)
        static const std::vector<std::string> kTrigger{kTriggerLayoutFireAndPower,
                                                       kTriggerLayoutOriginal};
        return kTrigger;
    }
    case Id::KiuOverShoulder: { // AzaharFrame kiu133: Camera, Kiu::FirstPerson::ViewFor's order
        static const std::vector<std::string> kView{kCameraFirstPerson, kOverShoulderRow,
                                                    kCameraGame};
        // AzaharFrame 1.3.0: the Game's Camera not offered yet (kGameCameraOffered).
        static const std::vector<std::string> kViewTwo{kCameraFirstPerson, kOverShoulderRow};
        return kGameCameraOffered ? kView : kViewTwo;
    }
    case Id::KiuBottomScreen: { // AzaharFrame kiu131: the stored order
        static const std::vector<std::string> kBottom{kBottomScreenOff, kBottomScreenPersistent,
                                                      kBottomScreenWrist};
        return kBottom;
    }
    case Id::KiuCutscenes: { // AzaharFrame kiu140: the stored order
        static const std::vector<std::string> kChoices{"In View", "Primary Screen"};
        return kChoices;
    }
    case Id::KiuHud: { // AzaharFrame kiu140: the stored order
        static const std::vector<std::string> kChoices{"Game's Own", "In View"};
        return kChoices;
    }
    case Id::KiuArm: { // AzaharFrame kiu140: the stored order
        static const std::vector<std::string> kChoices{"Off", "On"};
        return kChoices;
    }
    case Id::KiuPortraitsLinked: // AzaharFrame kiuaim
    case Id::KiuHudLinked: { // AzaharFrame kiu140: the stored order
        static const std::vector<std::string> kChoices{"Separate", "Linked"};
        return kChoices;
    }
    case Id::KiuPowerMenu: { // AzaharFrame kiuaim: the stored order
        static const std::vector<std::string> kChoices{kKiuPowerMenuOff, kKiuPowerMenuOffHand,
                                                       kKiuPowerMenuHealthBar,
                                                       kKiuPowerMenuMiddle,
                                                       kKiuPowerMenuScore};
        return kChoices;
    }
    case Id::KiuStickClick: { // AzaharFrame kiucam: the stored order
        static const std::vector<std::string> kChoices{kKiuStickClickCamera, kKiuStickClickSwap};
        return kChoices;
    }
    case Id::Kiu60Fps: { // AzaharFrame kiu60: the stored order
        static const std::vector<std::string> kChoices{"Off", "On"};
        return kChoices;
    }
    case Id::Pd3dsCamera: {
        static const std::vector<std::string> kChoices{"Off", "On"};
        return kChoices;
    }
    case Id::Pd3dsZoom: {
        static const std::vector<std::string> kChoices{"1x", "1.35x", "1.75x"};
        return kChoices;
    }
    case Id::PokeHudUpscaling: { // draft
        static const std::vector<std::string> kChoices{"MMPX", "xBRZ", "Same as Game", "Off"};
        return kChoices;
    }
    case Id::Pd3dsCompanion:
    case Id::PdCompanionFlat: {
        static const std::vector<std::string> kChoices{"Off", "On"};
        return kChoices;
    }
    case Id::Pd3dsCompanionLocation: { // the stored order
        static const std::vector<std::string> kChoices{"Secondary Screen", "Side Panel"};
        return kChoices;
    }
    case Id::KiuHideOffHand: { // AzaharFrame kiuhands: the stored order (hidden or not)
        static const std::vector<std::string> kChoices{"Shown", "Hidden"};
        return kChoices;
    }
    case Id::KiuTalkPortraits: { // AzaharFrame kiuaim: the stored order
        static const std::vector<std::string> kChoices{"Hidden", "Shown"};
        return kChoices;
    }
    case Id::WristSide: { // AzaharFrame kiu131: the stored order
        static const std::vector<std::string> kSide{kWristSideBack, kWristSideInside};
        return kSide;
    }
    case Id::KiuSnapTurn: { // AzaharFrame kiutoggles: kSnapTurnDegrees' order
        static const std::vector<std::string> kTurning{kTurningSmooth, kTurningSnaps[0],
                                                       kTurningSnaps[1], kTurningSnaps[2],
                                                       kTurningSnaps[3]};
        return kTurning;
    }
    case Id::WindowScale:
        return kScale;
    case Id::ImmersiveMode:
        return kMode;
    case Id::MarginX: // AzaharFrame fovaxis
    case Id::MarginY:
        return kWider;
    case Id::FoveatedRendering: { // AzaharVR foveation
        static const std::vector<std::string> kFoveated{
            Immersive::Names::kFoveationOff, Immersive::Names::kFoveationLow,
            Immersive::Names::kFoveationMedium, Immersive::Names::kFoveationHigh};
        return kFoveated;
    }
    case Id::SuperResolution: {
        static const std::vector<std::string> kSuperRes{"Off", "AMD CAS", "SGSR 1", "SGSR 2"};
        return kSuperRes;
    }
    case Id::MetaSuperResolution: {
        static const std::vector<std::string> kMetaSr{"Off", "Normal", "Quality"};
        return kMetaSr;
    }
    case Id::FrameGen: {
        static const std::vector<std::string> kFrameGen{"Off", "2x", "3x", "60", "90", "120"};
        return kFrameGen;
    }
    case Id::FoveationMiddleRate:
    case Id::FoveationOuterRate: {
        static const std::vector<std::string> kRates{"Full", "1/2", "1/4", "1/8", "1/16"};
        return kRates;
    }
    case Id::DsConsoleMode: {
        static const std::vector<std::string> kDsConsole{"Automatic", "DS", "DSi"};
        return kDsConsole;
    }
    case Id::DsScreenRotation: {
        static const std::vector<std::string> kDsRot{"0°", "90°", "270°"};
        return kDsRot;
    }
    case Id::DsPrimaryScreen: { // AzaharVR ds-follow3d, approved by the owner 2026-12-01: in the order of ds_primary_screen
        static const std::vector<std::string> kDsPrimary{"Top Screen", "3D Screen"};
        return kDsPrimary;
    }
    case Id::DepthOn:
        return kDepthOnChoices;
    case Id::DepthFollows:
        return kDepthFollowsChoices;
    case Id::DepthEdges: {
        static const std::vector<std::string> kDepthEdges{"Stretch", "Crop", "Overscan", "Black"};
        return kDepthEdges;
    }
    case Id::HostGameType: { // draft
        static const std::vector<std::string> kGameType{"Auto", "2D", "3D"};
        return kGameType;
    }
    case Id::StereoStyle: {
        static const std::vector<std::string> kStereoStyle{"Stereo Screen", "Diorama"};
        return kStereoStyle;
    }
    case Id::DominantEye: { // draft labels
        static const std::vector<std::string> kDominantEye{"Both Eyes", "Left", "Right"};
        return kDominantEye;
    }
    case Id::Synthetic3d: { // draft labels
        static const std::vector<std::string> kSynthetic3d{"Off", "Z-Buffer 3D", "Geometry 3D"};
        return kSynthetic3d;
    }
    case Id::DioramaVolume: { // draft labels
        static const std::vector<std::string> kDioramaVolume{"Flat", "Slices", "Bas-Relief",
                                                             "Extruded"};
        return kDioramaVolume;
    }
    case Id::DioramaShadows: { // draft labels
        static const std::vector<std::string> kShadows{"Off", "Soft", "Strong"};
        return kShadows;
    }
    case Id::DioramaAutoDepth: { // draft labels
        static const std::vector<std::string> kAutoDepth{"Off", "By Role"};
        return kAutoDepth;
    }
    case Id::StereoDebugTint: { // draft labels
        static const std::vector<std::string> kDebugTint{"Off", "Anaglyph", "Depth Heatmap",
                                                         "Layer IDs"};
        return kDebugTint;
    }
    case Id::Shader: { // draft labels (indexed by Vulkan::PostShaderId 0..8)
        static const std::vector<std::string> kShaders{
            "Off",           "Dot Matrix", "LCD (lcd3x)", "LCD Grid (zfast)",
            "SimpleTex LCD", "CRT (crt-pi)", "Fast CRT (zfast)", "Custom (.slang)",
            "CRT Geom"};
        return kShaders;
    }
    case Id::ColorCorrection: { // draft labels (DS has 3 choices; GB/GBA subset via ColorCorrectionOptions)
        static const std::vector<std::string> kCc{"Off", "DS Lite", "DS Phat"};
        return kCc;
    }
    case Id::GbPalette: { // draft labels (mGBA GBColorPresetList curated subset)
        static const std::vector<std::string> kGbPal{
            "Auto",      "DMG Green", "GB Pocket", "GB Light",  "Grayscale",
            "GBC Brown", "GBC Red",   "GBC Blue",  "GBC Green", "GBC Inverted"};
        return kGbPal;
    }
    case Id::GbaMapSplit: { // draft labels
        static const std::vector<std::string> kGbaMapSplit{"Merged", "Split All"};
        return kGbaMapSplit;
    }
    case Id::SecondScreen: {
        static const std::vector<std::string> kSecondScreen{"PokeDaisy", "GBA DS", "Off"};
        return kSecondScreen;
    }
    case Id::MapRefresh: { // kMapRefreshFrames
        static const std::vector<std::string> kMapRefresh{"0.5 s", "1 s", "1.5 s", "3 s"};
        return kMapRefresh;
    }
    case Id::BattleStyle: {
        static const std::vector<std::string> kBattleStyle{"Gen 4", "Gen 5"};
        return kBattleStyle;
    }
    case Id::QuickMenuStyle: {
        static const std::vector<std::string> kQuickMenuStyle{"Ring", "Grid"};
        return kQuickMenuStyle;
    }
    default:
        return kNone;
    }
}

namespace {
/// The values (0, 1, 2) of gba_second_screen the game has, ascending.
std::vector<int> SecondScreenHas(const CoreCaps& core) {
    std::vector<int> has;
    for (int i = 0; i < 3; i++) {
        const uint32_t bit = Common::AltCore::SecondScreenBit(static_cast<uint32_t>(i));
        if ((core.second_screen_choices & bit) != 0) {
            has.push_back(i);
        }
    }
    return has;
}
} // namespace

std::vector<std::string> ResolutionOptions(const CoreCaps& core) {
    if (Is3ds(core)) {
        return OptionsFor(Id::InternalResolution);
    }
    const auto own = Common::AltCore::OwnPixels(core.kind);
    std::vector<std::string> out;
    for (int n = 1; n <= kMaxResolution; n++) {
        out.push_back(std::to_string(n) + "x (" + std::to_string(own.width * n) + "x" +
                      std::to_string(own.height * n) + ")");
    }
    return out;
}

std::vector<std::string> RefreshRateOptions(unsigned rates) {
    std::vector<std::string> out;
    if (RefreshRate::Shown(rates)) {
        out.push_back("Off");
        out.push_back("Auto");
    }
    for (std::size_t i = 0; i < RefreshRate::kHz.size(); i++) {
        if ((rates & (1u << i)) != 0) {
            out.push_back(std::to_string(RefreshRate::kHz[i]) + " Hz");
        }
    }
    return out;
}

std::vector<std::string> BottomScreenReticleOptions(bool gaze_available) {
    std::vector<std::string> out = OptionsFor(Id::BottomScreenReticle);
    if (gaze_available) {
        out.push_back("Eye Gaze");
    }
    return out;
}

const std::vector<std::string>& DepthOnOptions(bool by_slot) {
    return by_slot ? kDepthOnSlotChoices : OptionsFor(Id::DepthOn);
}

std::vector<int> TextureFiltersFor(const CoreCaps& core) {
    std::vector<int> out;
    for (const int f : kTextureFilters) {
        if (!::Settings::LacksTextureFilter(Common::AltCore::GroupOf(core.kind),
                                            static_cast<unsigned>(f))) {
            out.push_back(f);
        }
    }
    return out;
}

std::vector<std::string> TextureFilterOptions(const CoreCaps& core) {
    if (std::vector<std::string> own = HostTextureFilters(core); !own.empty()) {
        return own;
    }
    const auto& names = OptionsFor(Id::TextureFilter);
    std::vector<std::string> out;
    for (const int f : TextureFiltersFor(core)) {
        const auto at = std::find(kTextureFilters.begin(), kTextureFilters.end(), f);
        out.push_back(names[static_cast<std::size_t>(at - kTextureFilters.begin())]);
    }
    return out;
}

std::vector<int> ShadersFor(const CoreCaps& core) {
    if (std::vector<int> own = HostShaders(core); !own.empty()) {
        return own;
    }
    if (core.kind == Common::AltCore::CoreKind::GB) {
        return {0, 1, 2, 3, 4, 8, 5, 7}; // Off, Dot Matrix, LCD3x, LCD Grid, SimpleTex, CRT Geom, CRT, Custom
    }
    if (core.kind == Common::AltCore::CoreKind::GBA) {
        return {0, 2, 3, 4, 1, 8, 5, 7}; // Off, LCD3x, LCD Grid, SimpleTex, Dot Matrix, CRT Geom, CRT, Custom
    }
    if (Common::AltCore::IsDs(core.kind)) {
        return {0, 2, 3, 4, 8, 5, 7}; // Off, LCD3x, LCD Grid, SimpleTex, CRT Geom, CRT, Custom
    }
    return {0, 2, 3, 8, 5, 6, 7}; // 3DS: Off, LCD3x, LCD Grid, CRT Geom, CRT (crt-pi), Fast CRT, Custom
}

std::vector<std::string> ShaderOptions(const CoreCaps& core) {
    const auto& all = OptionsFor(Id::Shader);
    std::vector<std::string> out;
    for (const int id : ShadersFor(core)) {
        out.push_back(all[static_cast<std::size_t>(id)]);
    }
    return out;
}

std::vector<std::string> ColorCorrectionOptions(const CoreCaps& core) {
    if (Common::AltCore::IsDs(core.kind)) {
        return OptionsFor(Id::ColorCorrection); // Off, DS Lite, DS Phat
    }
    return {"Off", "On"};
}

std::vector<std::string> SecondScreenOptions(const CoreCaps& core) {
    const auto& all = OptionsFor(Id::SecondScreen);
    std::vector<std::string> out;
    for (const int i : SecondScreenHas(core)) {
        out.push_back(all[static_cast<std::size_t>(i)]);
    }
    return out;
}

int SecondScreenValue(const CoreCaps& core, int index) {
    const auto has = SecondScreenHas(core);
    if (has.empty()) {
        return 0;
    }
    return has[static_cast<std::size_t>(std::clamp(index, 0, static_cast<int>(has.size()) - 1))];
}

// AzaharVR passthrough
std::vector<std::string> BackgroundOptions(bool passthrough_ok) {
    std::vector<std::string> out = OptionsFor(Id::Background);
    if (!passthrough_ok) {
        out.erase(out.begin() + 1);
    }
    return out;
}

int BackgroundValue(bool passthrough_ok, int index) {
    const int most = passthrough_ok ? 2 : 1;
    const int i = std::clamp(index, 0, most);
    return !passthrough_ok && i == 1 ? 2 : i;
}

std::string BackgroundOptionTip(bool passthrough_ok, int index) {
    return ExplainOption(Id::Background, BackgroundValue(passthrough_ok, index));
}

Lock SeeThroughSkyLock(bool passthrough_ok, int background) {
    return BackgroundIndex(passthrough_ok, background) == 0 ? Lock::BackgroundBlack : Lock::None;
}

int BackgroundIndex(bool passthrough_ok, int value) {
    if (value == 2) {
        return passthrough_ok ? 2 : 1;
    }
    return value == 1 && passthrough_ok ? 1 : 0;
}

int SecondScreenIndex(const CoreCaps& core, int value) {
    const auto has = SecondScreenHas(core);
    const auto exact = std::find(has.begin(), has.end(), value);
    if (exact != has.end()) {
        return static_cast<int>(exact - has.begin());
    }
    return 0; // the first the game has: ChooseDriver's fallback is the same
}

std::string LabelFor(Id id) {
    switch (id) {
    case Id::Continue:
        return "Continue";
    case Id::QuickSave:
        return "Quick Save";
    case Id::QuickLoad:
        return "Quick Load";
    case Id::SaveState:
        return "Save State";
    case Id::LoadState:
        return "Load State";
    case Id::Screenshot:
        return "Screenshot";
    case Id::Restart:
        return "Restart";
    case Id::AzaharWindow:
        return WindowName();
    case Id::SwitchToFlat:
        return "Switch to Flat";
    case Id::FillView: // AzaharFrame fovaxis
        return ::FrameXr::Immersive::Names::kFillView;
    case Id::CloseGame:
        return "Close Game";
    case Id::ResetPosition:
        return "Reset Position";
    case Id::MoveScreensMode: // AzaharVR
        return "Move Screens";
    case Id::SwapScreens:
        return "Swap Screens";
    case Id::HideBottomScreen:
        return "Hide Secondary Screen";
    case Id::GazeDimSecondary:
        return "Gaze-Dim Secondary Screen";
    case Id::GazeDimAmount: // draft
        return "Dim Amount";
    case Id::ScreenShape: // draft: was Screen Shape
        return "Aspect Ratio";
    case Id::ScreenCurve:
        return "Screen Curve";
    case Id::ScreenLayout:
        return "Screen Layout";
    case Id::ScreenGap:
        return "Screen Gap";
    case Id::PrimaryScreenSize: // draft label
        return "Primary Screen Size";
    case Id::SecondaryScreenSize: // draft label
        return "Secondary Screen Size";
    case Id::FreeScreenPosition: // draft label
        return "Free Screen Position";
    case Id::MoveScreens:
        return "Detach Screens";
    case Id::TouchpadTouch: // AzaharFrame menuux
        return "Touchpad";
    case Id::BottomScreenReticle: // AzaharFrame mouse
        return "Bottom Screen Reticle";
    case Id::ReticleAtEdge:
        return "At Edge";
    case Id::ReticleSpeed: // AzaharFrame reticle
        return "Reticle Speed";
    case Id::ReticleCenter: // AzaharFrame fixes7
        return "Aim Only While Pressed";
    case Id::ReticleStick: // AzaharFrame kiu: was Stick Moves Reticle
        return "Right Stick Moves Touch";
    case Id::ScopeMore:
        return "Use Global Values for All";
    case Id::MouseMode: // AzaharFrame padsui
        return "Mouse Mode";
    case Id::RecentreAtEdge:
        return "Recentre at Edge";
    case Id::UseDevice:
        return "Use This Device";
    case Id::ShareButtons: // draft
        return "Share Buttons";
    case Id::CursorSpeed:
        return "Cursor Speed";
    case Id::EditControls:
        return "Edit Controls";
    case Id::RemapCancel:
        return "Cancel";
    case Id::RemapReset:
        return "Reset to Default";
    case Id::RemapDone:
        return "Done";
    case Id::ImmersiveOffset:
        return "Immersive Offset";
    case Id::ImmersiveOffsetReset:
        return "Reset";
    case Id::ShowStats:
        return "Show Stats";
    case Id::StatsPosition:
        return "Stats Position";
    case Id::Background:
        return "Background";
    case Id::KeyColor: // AzaharVR passthrough
        return "Key Colour"; // owner 2026-12-09
    case Id::SeeThroughSky:
        return "See-Through Sky";
    case Id::UseAllCpuCores: // AzaharVR cpuwide: text not approved yet
        return "Use All CPU Cores";
    case Id::FaceButtons:
    case Id::PcFaceButtons: // AzaharVR
        return "Face Buttons";
    case Id::ControllerType: // AzaharVR pchelp
        return Input::kControllerTypeLabel;
    case Id::MotionControls:
        return "Motion Controls";
    case Id::GyroAim: // AzaharFrame kiugyro
        return "Aiming";
    case Id::GyroSensitivity:
        return "Gyro Sensitivity";
    case Id::TurnZone:
        return "Turn Zone";
    case Id::TurnSpeed: // AzaharFrame fixa: the left and right one
        return "Horizontal Turn Speed";
    case Id::TurnSpeedVertical:
        return "Vertical Turn Speed";
    case Id::Recoil:
        return "Recoil";
    case Id::WeaponInHand: // AzaharFrame kiuguns
        return "Weapon in Hand";
    case Id::LaserSight:
        return "Laser Sight";
    case Id::MuzzleFlash: // AzaharFrame kiuflash
        return "Muzzle Flash";
    case Id::Projectiles:
        return "Projectiles";
    case Id::ProjectileSize:
        return "Projectile Size";
    case Id::ProjectileSpeed:
        return "Projectile Speed";
    case Id::RecoilCharged: // AzaharFrame kiufix
        return "Charged Shot";
    case Id::RecoilRapid:
        return "Rapid Fire";
    case Id::WeaponSize:
        return "Weapon Size";
    case Id::WeaponScale:
        return "Weapon Scale";
    case Id::CalibrateAim: // AzaharFrame kiuaim2: was Calibrate Aim
        return "Check Aim";
    case Id::KeepOnScreen: // AzaharFrame kiuaim3
        return "Keep Reticle on Screen";
    case Id::GripFreesAim:
        return "Grip Frees Aim";
    case Id::TurnZoneFrom:
        return "Turn Zone From";
    case Id::WeaponOpacity: // AzaharFrame kiuopacity
        return "Weapon Opacity";
    case Id::ProjectileOpacity:
        return "Projectile Opacity";
    case Id::MuzzleFlashSize: // AzaharFrame kiuweap2
        return "Muzzle Flash Size";
    case Id::TriggerLayout: // AzaharFrame kiufire
        return kTriggerLayoutRow;
    case Id::KiuBottomScreen: // AzaharFrame kiu131
        return kBottomScreenRow;
    case Id::KiuBottomSize:
        return kBottomScreenSizeRow;
    case Id::WristScreenSize: // AzaharVR
        return kWristScreenSizeRow;
    case Id::KiuBottomOpacity:
        return kBottomScreenOpacityRow;
    case Id::WristScreenOpacity: // AzaharVR
        return kWristScreenOpacityRow;
    case Id::KiuBottomReset:
        return kBottomScreenResetRow;
    case Id::WristSide:
        return kWristSideRow;
    case Id::KiuWristAngle: // AzaharFrame kiu140
        return kKiuWristAngleRow;
    case Id::WristScreenAngle: // AzaharVR
        return kWristScreenAngleRow;
    case Id::KiuWristAlong: // AzaharFrame kiu140
        return kKiuWristAlongRow;
    case Id::WristScreenAlong: // AzaharVR
        return kWristScreenAlongRow;
    case Id::KiuCutscenes: // AzaharFrame kiu140
        return kKiuCutscenesRow;
    case Id::KiuHud: // AzaharFrame kiu140
        return kKiuHudRow;
    case Id::KiuHudSize: // AzaharFrame kiu140
        return kKiuHudSizeRow;
    case Id::KiuHudOpacity: // AzaharFrame kiuhs3a
        return kKiuHudOpacityRow;
    case Id::KiuArm: // AzaharFrame kiu140
        return kKiuArmRow;
    case Id::KiuHudLinked: // AzaharFrame kiu140
        return kKiuHudLinkedRow;
    case Id::KiuHudAcross: // AzaharFrame kiu140
        return kKiuHudAcrossRow;
    case Id::KiuHudHeight: // AzaharFrame kiu140
        return kKiuHudHeightRow;
    case Id::KiuBarAcross: // AzaharFrame kiu140
        return kKiuBarAcrossRow;
    case Id::KiuBarHeight: // AzaharFrame kiu140
        return kKiuBarHeightRow;
    case Id::KiuScoreAcross: // AzaharFrame kiu140
        return kKiuScoreAcrossRow;
    case Id::KiuScoreHeight: // AzaharFrame kiu140
        return kKiuScoreHeightRow;
    case Id::KiuSubtitleHeight: // AzaharFrame kiu140
        return kKiuSubtitleHeightRow;
    case Id::KiuSubtitleSize: // AzaharFrame kiu140
        return kKiuSubtitleSizeRow;
    case Id::KiuPowerMenu: // AzaharFrame kiuaim
        return kKiuPowerMenuRow;
    case Id::KiuPowerMenuAcross:
        return kKiuPowerMenuAcrossRow;
    case Id::KiuPowerMenuHeight:
        return kKiuPowerMenuHeightRow;
    case Id::KiuPowerMenuOpacity:
        return kKiuPowerMenuOpacityRow;
    case Id::KiuStickClick: // AzaharFrame kiucam
        return kKiuStickClickRow;
    case Id::Kiu60Fps: // AzaharFrame kiu60
        return kKiu60FpsRow;
    case Id::Pd3dsCamera:
        return kPd3dsCameraRow;
    case Id::Pd3dsCompanion:
        return kPd3dsCompanionRow;
    case Id::Pd3dsCompanionLocation:
        return kPd3dsCompanionWhereRow;
    case Id::PdCompanionFlat:
        return kPdCompanionFlatRow;
    case Id::Pd3dsZoom:
        return kPd3dsZoomRow;
    case Id::KiuHideOffHand: // AzaharFrame kiuhands
        return kKiuHideOffHandRow;
    case Id::KiuTalkPortraits: // AzaharFrame kiuaim
        return kKiuTalkPortraitsRow;
    case Id::KiuBottomHudHeader: // AzaharFrame kiuhud2
        return kKiuBottomHudHeading;
    case Id::KiuBottomHudHearts:
        return kKiuBottomHudHeartsRow;
    case Id::KiuBottomHudItems:
        return kKiuBottomHudItemsRow;
    case Id::KiuBottomHudPopup:
        return kKiuBottomHudPopupRow;
    case Id::KiuTalkPortraitsOpacity:
        return kKiuTalkPortraitsOpacityRow;
    case Id::KiuPortraitsLinked:
        return kKiuPortraitsLinkedRow;
    case Id::KiuPortraitsAcross:
        return kKiuPortraitsAcrossRow;
    case Id::KiuPortraitsHeight:
        return kKiuPortraitsHeightRow;
    case Id::KiuReticleSize:
        return kReticleSizeRow;
    case Id::KiuMarkerSize: // AzaharVR
        return kMarkerSizeRow;
    case Id::KiuOverShoulder: // AzaharFrame kiu133
        return kCameraRow;
    case Id::KiuPitOpacity:
        return kPitOpacityRow;
    case Id::KiuSnapTurn:
        return kTurningRow;
    case Id::CalibrateAimReset:
        return "Reset";
    case Id::AngelsAimLink: // AzaharFrame kiuaim
        return kAimPageTitle;
    case Id::AngelsAimReport:
        return "Report an Issue";
    case Id::AngelsAimSend:
        return "Send Report";
    case Id::ShowControllers:
        return "Show Controllers";
    case Id::ControllersInFront: // AzaharFrame ctrlfront
        return "Controllers in Front of Screen";
    case Id::WindowScale:
        return "Window Scale";
    case Id::Depth3d:
        return Immersive::Names::kDepth3d; // AzaharFrame natural
    case Id::InternalResolution: // AzaharFrame menuux
        return "Internal Resolution";
    case Id::DynamicResolution:
        return "Dynamic Resolution";
    case Id::TextureFilter:
        return "Texture Filter";
    case Id::AsyncShaders:
        return "Async Shader Compilation";
    case Id::AccurateImageCopies: // AzaharFrame accxfer
        return "Accurate Image Copies";
    case Id::FastForwardSpeed:
        return "Fast Forward Speed";
    case Id::FastForwardAudio:
        return "Fast Forward Audio";
    case Id::ImmersiveMode:
        return "Immersive Mode";
    case Id::MarginX: // AzaharFrame fovaxis (one Render Margin row before)
        return ::FrameXr::Immersive::Names::kRenderMarginHorizontal;
    case Id::MarginY:
        return ::FrameXr::Immersive::Names::kRenderMarginVertical;
    case Id::GameFov:
        return "Immersive Game FOV";
    case Id::CameraPullback: // draft
        return "Camera Distance";
    case Id::MatchCamera: // AzaharFrame depth, fovonce
        return "Detect Game FOV";
    case Id::ScaleX:
        return ::FrameXr::Immersive::Names::kHorizontalScale;
    case Id::ScaleY:
        return ::FrameXr::Immersive::Names::kVerticalScale;
    case Id::HudSpacingX: // AzaharFrame hudmove
        return ::FrameXr::Immersive::Names::kHudSpacingHorizontal;
    case Id::HudSpacingY:
        return ::FrameXr::Immersive::Names::kHudSpacingVertical;
    case Id::ScaleMode: // AzaharFrame fovscale
        return ::FrameXr::Immersive::Names::kScaleMode;
    case Id::WorldScale:
        return Immersive::Names::kWorldScale; // AzaharFrame natural
    case Id::FollowScreen:
        return Immersive::Names::kFollowScreen;
    case Id::MotionClarity: // AzaharFrame flash; fixa: both rows are "Motion Clarity"
    case Id::MotionClarityNormal:
        return Immersive::Names::kMotionClarity;
    case Id::MatchBottom: // AzaharFrame fixa
    case Id::MatchBottomNormal:
        return Immersive::Names::kMatchBottom;
    case Id::ScreenAsPanel: // AzaharFrame projdef
        return Immersive::Names::kScreenAsPanel;
    case Id::RefreshRate: // AzaharVR
        return Immersive::Names::kRefreshRate;
    case Id::FoveatedRendering: // AzaharVR foveation
        return Immersive::Names::kFoveatedRendering;
    case Id::FoveationInnerRadius:
        return Immersive::Names::kFoveationInnerRadius;
    case Id::FoveationMiddleRadius:
        return Immersive::Names::kFoveationMiddleRadius;
    case Id::FoveationMiddleRate:
        return Immersive::Names::kFoveationMiddleRate;
    case Id::FoveationOuterRate:
        return Immersive::Names::kFoveationOuterRate;
    case Id::MoreSettings:
        return "More Settings";
    case Id::SavesHeader: // AzaharFrame autosave
        return "Saves";
    case Id::GamesHeader: // AzaharVR
        return "Games";
    case Id::DownloadGameCovers:
        return Common::CoverText::kSetting;
    case Id::DownloadThumbnails:
        return Common::CoverText::kDownload;
    case Id::HelpHeader: // AzaharFrame crashreport
        return "Help";
    case Id::ReportProblem:
        return "Report a Problem";
    case Id::AboutApp:
        return std::string("About ") + Common::FrameProduct::kName;
    case Id::UseGlobal: // AzaharFrame useglobal: the chip
        return "This Game";
    case Id::Autosave:
    case Id::AutosaveCard:
        return "Autosave";
    case Id::AutosaveEvery:
        return "Every";
    case Id::AutosaveKeep:
        return "Keep";
    case Id::AutosaveEntry:
        return "Autosave";
    case Id::AutosaveSettings:
        return "Settings";
    case Id::UndoLoad:
        return "Undo Load";
    case Id::DownloadCheats: // AzaharFrame cheatstab
        return "Download";
    case Id::CheatsWindow:
        return WindowName();
    case Id::InstallMods: // AzaharFrame texui
        return "Install Mods";
    case Id::ModRemove:
        return "Remove";
    case Id::ModInstall:
        return "Install";
    case Id::CustomTextures:
        return "Custom Textures";
    case Id::TexturePreload:
        return "Preload";
    case Id::RestartGame:
        return "Restart";
    case Id::TurnBackOn: // AzaharFrame compat
        return "Turn Back On";
    case Id::DownloadPacks:
        return "Download Packs";
    case Id::PackDownload:
        return "Download";
    case Id::PackCancel:
    case Id::ModCancel: // AzaharFrame integ3
        return "Cancel";
    case Id::PackDelete:
        return "Delete";
    case Id::PackCustomize: // AzaharFrame texparts
        return "Customize";
    case Id::PartsAllOn:
        return "All On";
    case Id::PartsAllOff:
        return "All Off";
    case Id::PartUp:
    case Id::LayerUp: // AzaharFrame texlayers
        return "Move Up";
    case Id::PartDown:
    case Id::LayerDown:
        return "Move Down";
    case Id::InstallFromZip: // AzaharFrame zipinstall
        return "Install from Zip";
    case Id::GamesSearchClear: // AzaharVR: the Games tab
        return "Clear Search";
    case Id::HomebrewInstall: // AzaharFrame emerald
        return "Install";
    case Id::HomebrewUpdate:
        return "Update";
    case Id::HomebrewPlay:
        return "Play";
    case Id::HomebrewReinstall: // AzaharFrame ui3
        return "Reinstall";
    case Id::HomebrewCheck:
        return "Check for Updates";
    case Id::OptimizePack: // AzaharFrame ui3
        return std::string("Optimize for ") + Common::FrameProduct::kHeadset;
    case Id::OptimizeStop:
        return "Stop";
    case Id::UseOriginal:
        return "Use Original";
    case Id::RemoveOriginal: // AzaharFrame ui3
        return "Remove Original";
    case Id::OptimizeNudge:
        return "Optimize";
    case Id::UpdateNote:
        return "Update";
    case Id::AddCheat: // AzaharFrame ui2
        return "Add Cheat";
    case Id::CheatsOtherVersion: // AzaharFrame scroll
        return "For Another Version";
    case Id::CheatGroup:
        return "Cheat Category";
    case Id::InstallCheatFile:
        return "Install from File";
    case Id::Ctgp7Install: // AzaharFrame ctgp7
        return "Install";
    case Id::Ctgp7Launch:
        return "Launch";
    case Id::Ctgp7Cancel:
        return "Cancel";
    case Id::Ctgp7Website:
        return "Official Website";
    case Id::Ctgp7Uninstall:
        return "Uninstall";
    case Id::CoreHeader:
        return "Console";
    case Id::ExperimentalHeader:
        return Immersive::Names::kExperimental;
    case Id::GbaSolarLevel:
        return "Solar Sensor Level";
    case Id::DsConsoleMode:
        return "Console Mode";
    case Id::SecondScreen:
        return "Second Screen";
    case Id::AllowGameEditing:
        return "Allow Game Editing";
    case Id::GbaDsHeader:
        return "GBA DS";
    case Id::PokeDaisyHeader:
        return "PokeDaisy";
    case Id::RotatePages:
        return "Rotate Pages";
    case Id::TurnPage:
        return "Turn Page";
    case Id::MapRefresh:
        return "Map Update";
    case Id::PokeHudUpscaling: // draft
        return "HUD Upscaling";
    case Id::AutoRun:
        return "Auto-Run";
    case Id::RunIndoors:
        return "Run Indoors";
    case Id::WildEncounters:
        return "Wild Encounters";
    case Id::ReusableTms:
        return "Reusable TMs";
    case Id::InstantText:
        return "Instant Text";
    case Id::TradeEvolutions:
        return "Trade Evolutions";
    case Id::PokeHud:
        return "HUD";
    case Id::PokeDarkMode:
        return "Dark Mode";
    case Id::BattleInfo:
        return "Battle Info";
    case Id::BattleHints:
        return "Battle Hints";
    case Id::OneTapMoves:
        return "One-Tap Moves";
    case Id::BattleStyle:
        return "Battle Style";
    case Id::QuickMenuStyle:
        return "Quick Menu";
    case Id::LayerDepth:
        return "Layer Separation";
    case Id::MenuPausesGame: // AzaharVR
        return "Menu Pauses Game";
    case Id::MenuSounds:
        return "Menu Sounds";
    case Id::Ds3dDepth:
        return "3D Scene Depth";
    case Id::InvertDepth:
        return "Invert Depth";
    case Id::DepthEdges:
        return "Edge Fill";
    case Id::DepthOn:
        return kDepthOnLabel;
    case Id::DepthFollows:
        return kDepthFollowsLabel;
    case Id::StereoStyle: // draft
        return "3D Style";
    case Id::DominantEye: // draft
        return "Dominant Eye";
    case Id::DioramaVolume:
        return "Layer Thickness";
    case Id::DioramaShadows: // draft
        return "Shadows";
    case Id::DioramaAutoDepth: // draft
        return "Auto Depth";
    case Id::HudDepth: // draft
        return "HUD Depth";
    case Id::Convergence: // draft
        return "Convergence";
    case Id::EyeTrackedConvergence:
        return "Eye-Tracked Convergence";
    case Id::HoloWindow: // owner 2026-12-08: keeps its name
        return "Window Parallax";
    case Id::EyeConvergenceSpeed:
        return "Eye Convergence Speed";
    case Id::StereoDebugTint: // draft
        return "3D Debug View";
    case Id::Synthetic3d: // draft
        return "3D Conversion";
    case Id::CameraZoom: // draft
        return "3D Field of View";
    case Id::Shader: // draft
        return "Shader";
    case Id::BrowseShader: // draft
        return "Custom Shader";
    case Id::ShaderStrength: // draft
        return "Shader Strength";
    case Id::CrtCurvature: // draft
        return "CRT Curvature";
    case Id::ShaderSecondary: // draft
        return "Shader on Secondary Screen";
    case Id::SuperResolution:
        return "Super Resolution";
    case Id::SuperResolutionSharpness:
        return "Sharpness";
    case Id::MetaSuperResolution:
        return "Meta Super Resolution";
    case Id::FrameGen:
        return "Frame Generation";
    case Id::FrameGenFlow:
        return "Flow Scale";
    case Id::ImportLosslessDll: // draft
        return "Import Lossless.dll";
    case Id::OptimizePreset:
        return "Optimize";
    case Id::DioramaShader: // draft
        return "Shader in Diorama";
    case Id::ColorCorrection: // draft
        return "Colour Correction";
    case Id::GbPalette: // draft
        return "GB Palette";
    case Id::GbaMapSplit: // draft
        return "Map Layer Split";
    case Id::DsTouchEnabled:
        return "Touch Screen Input";
    case Id::DsMicBlow:
        return "Microphone Blow";
    case Id::DsLidToggle:
        return "Close Lid";
    case Id::DsScreenRotation:
        return "Screen Rotation";
    case Id::DsPrimaryScreen: // AzaharVR ds-follow3d, approved by the owner 2026-12-01
        return "Primary Screen";
    case Id::ImportSave:
        return "Import Save";
    case Id::HostConsoleButton:
        return HostConsoleButton();
    case Id::HostGameType: // draft
        return "Game Type";
    case Id::More3dSettings: // drafts
        return "More 3D Settings";
    case Id::PictureSettings:
        return "Picture";
    case Id::PerformanceSettings:
        return "Performance";
    default:
        return {};
    }
}

std::string ExplainOption(Id id, int index) {
    if (id == Id::Background) { // owner 2026-12-09 (Boto VR's, with "screens")
        switch (index) {
        case 0:
            return "A black space around the screens.";
        case 1:
            return "The headset's cameras show your room around the screens.";
        case 2:
            return "One flat colour around the screens, for Virtual Desktop or OBS to remove.";
        default:
            break;
        }
    }
    if (id == Id::FastForwardAudio) { // owner 2026-12-09, in kFastForwardAudio's order
        switch (index) {
        case 0:
            return "The sound plays faster and higher.";
        case 1:
            return "The sound plays faster at its own pitch.";
        case 2:
            return "The sound plays at normal speed.";
        case 3:
            return "No sound while fast forwarding.";
        default:
            break;
        }
    }
    if (id == Id::ControllersInFront) { // AzaharFrame ctrlfront; drafts
        switch (index) {
        case 0:
            return "The screens and menus always cover the controllers.";
        case 1:
            return "In front of the Primary Screen only.";
        case 2:
            return "In front of the Secondary Screen only.";
        case 3:
            return "In front of either screen.";
        default:
            break;
        }
    }
    if (id == Id::ScreenLayout) { // drafts
        switch (index) {
        case 0:
            return "Below the Primary Screen.";
        case 1:
            return "To the right of the Primary Screen.";
        case 2:
            return "On the wrist of the hand you don't aim with.";
        default:
            break;
        }
    }
    if (id == Id::MoveScreens) { // Detach Screens; drafts
        switch (index) {
        case 0:
            return "Both screens move together.";
        case 1:
            return "The Secondary Screen moves on its own.";
        case 2:
            return "Each screen moves on its own.";
        default:
            break;
        }
    }
    if (id == Id::SuperResolution) { // drafts
        switch (index) {
        case 1:
            return "Sharpens the picture.";
        case 2:
            return "Upscales from the current frame.";
        case 3:
            // owner 2026-12-08: keep the name, say how it differs (vk_post_process.cpp kFragSgsr2)
            return "Blends earlier frames to upscale, like SGSR 2, but guesses motion from the "
                   "picture since 3DS games give no motion data.";
        default:
            break;
        }
    }
    if (id == Id::FrameGen) { // drafts; the fixed and target rates stop at the headset's rate
        switch (index) {
        case 1:
            return "Doubles the frame rate.";
        case 2:
            return "Triples the frame rate.";
        case 3:
            return "Adds frames up to 60 FPS.";
        case 4:
            return "Adds frames up to 90 FPS.";
        case 5:
            return "Adds frames up to 120 FPS.";
        default:
            break;
        }
    }
    if (id == Id::DsPrimaryScreen) { // AzaharVR ds-follow3d, approved by the owner 2026-12-01
        switch (index) {
        case 0:
            return "The DS's top screen. Swap Screens changes it.";
        case 1:
            return "The screen with the game's 3D picture, also when the game moves it. Swap "
                   "Screens works until the next move.";
        default:
            break;
        }
    }
    if (id == Id::MatchCamera) { // AzaharFrame fovonce
        switch (index) {
        case 0:
            return "Uses Immersive Game FOV as set.";
        case 1:
            return "Measures it once while you play and saves it. Choose again to remeasure.";
        case 2:
            return "Keeps measuring and eases into changes.";
        default:
            break;
        }
    }
    if (id == Id::ScaleMode) { // AzaharFrame fovscale
        switch (index) {
        case 0:
            return ::FrameXr::Immersive::Names::kScaleStretchTip;
        case 1:
            return ::FrameXr::Immersive::Names::kScaleFieldOfViewTip;
        default:
            break;
        }
    }
    if (id == Id::TriggerLayout) { // AzaharFrame kiufire: by the shown order (TriggerLayoutIndexOf)
        return index == 0 ? kTriggerLayoutFireAndPowerTip
                          : (index == 1 ? kTriggerLayoutOriginalTip : "");
    }
    if (id == Id::AccurateImageCopies) { // AzaharFrame xfergpu: the owner's words
        switch (index) {
        case 0:
            return "No effect on performance, but graphical glitches may occur.";
        case 1:
            return "Fixes glitches only where a game needs it. Little to no effect on performance.";
        case 2:
            return "Makes every image copy exact. Substantially lowers performance.";
        default:
            break;
        }
    }
    // Approved by the owner (2026-12-08) unless marked draft. A choice with no text of its own
    // shows the row's tooltip.
    if (id == Id::DepthEdges) {
        switch (index) {
        case 0:
            return "Repeats the edge.";
        case 1:
            return "Trims both sides.";
        case 2:
            return "Shows the game's hidden edge.";
        case 3:
            return "Leaves it black.";
        default:
            break;
        }
    }
    if (id == Id::Synthetic3d) {
        switch (index) {
        case 1:
            return "Fast, but edges around objects can smear.";
        case 2:
            return "Cleaner edges, but uses more GPU.";
        default:
            break;
        }
    }
    if (id == Id::DominantEye) {
        return index == 0 ? "Both eyes shift a little." : "";
    }
    if (id == Id::StereoStyle) {
        switch (index) {
        case 0:
            return "3D on a flat screen, like a 3D TV.";
        case 1:
            return "Each layer floats at its own distance.";
        default:
            break;
        }
    }
    if (id == Id::DioramaVolume) {
        switch (index) {
        case 1:
            return "Stacks copies.";
        case 2:
            return "Brighter parts stick out.";
        case 3:
            return "Adds sides.";
        default:
            break;
        }
    }
    if (id == Id::DioramaAutoDepth) {
        return index == 1 ? "Moves layers forward or back by what's on them." : "";
    }
    if (id == Id::GbaMapSplit) {
        switch (index) {
        case 0:
            return "Keeps the map flat.";
        case 1:
            return "Gives each map layer its own depth.";
        default:
            break;
        }
    }
    return "";
}

bool HasOptionTips(Id id) {
    return id == Id::Background || id == Id::FastForwardAudio || // owner 2026-12-09
           id == Id::AccurateImageCopies || id == Id::MatchCamera ||
           id == Id::ScaleMode || // AzaharFrame fovscale
           id == Id::ControllersInFront || // AzaharFrame ctrlfront
           id == Id::TriggerLayout ||      // AzaharFrame kiufire
           id == Id::DepthEdges ||
           id == Id::DominantEye || id == Id::Synthetic3d || id == Id::StereoStyle ||
           id == Id::HostGameType ||
           id == Id::DioramaVolume || id == Id::DioramaAutoDepth || id == Id::GbaMapSplit ||
           id == Id::ScreenLayout || id == Id::MoveScreens || id == Id::SuperResolution ||
           id == Id::FrameGen;
}

std::string ExplainFor(Id id, const CoreCaps& core) {
    if (std::string own = HostExplain(id, core); !own.empty()) {
        return own;
    }
    if (id == Id::FaceButtons && !Is3ds(core)) {
        return "How A, B, X and Y map to the game's buttons.";
    }
    if (id == Id::PcFaceButtons && !Is3ds(core)) {
        return "How A, B, X and Y map to the game's buttons. Alternate puts Y on the right "
               "controller and B on the left.";
    }
    if (id == Id::InternalResolution && !Is3ds(core)) { // GBA and Game Boy games
        return "Higher is sharper.";
    }
    return ExplainFor(id);
}

std::string ExplainFor(Id id) {
    switch (id) {
    case Id::UseGlobal: // AzaharFrame useglobal: the chip's action
        return "Use Global Value";
    case Id::ReticleSpeed: // AzaharFrame reticle
        return "How far the reticle moves when you turn your head or the controller.";
    case Id::ReticleCenter: // AzaharFrame fixes7
        return "Keeps the reticle centred on the Bottom Screen. It moves only while you hold the trigger or click, and returns to the centre when you let go.";
    case Id::ReticleStick: // AzaharFrame kiu
        return "The right stick moves the Secondary Screen's touch point, instead of the C-Stick.";
    case Id::HideBottomScreen: // draft: the change needs a restart (its toast says so)
        return "Shows only the Primary Screen, from the next time the game starts.";
    case Id::GazeDimSecondary: // draft
        return "Dims the Secondary Screen until you look at it.";
    case Id::GazeDimAmount: // draft
        return "How much the Secondary Screen dims while you're not looking at it.";
    case Id::ScreenShape: // draft
        return "The Primary Screen's aspect ratio, for games or mods that change it.";
    case Id::ScreenCurve:
        return "Bends the Primary Screen so its sides come toward you.";
    case Id::ScreenLayout: // draft
        return "Where the Secondary Screen sits.";
    case Id::ScreenGap: // draft
        return "How far apart the two screens are.";
    case Id::MoveScreens: // draft (Detach Screens had no tooltip)
        return "Which screens move on their own when you grab them.";
    case Id::BottomScreenReticle: // draft (had no tooltip)
        return "Aims at the Bottom Screen with a controller or your head, and the trigger touches there.";
    case Id::ReticleAtEdge: // draft (had no tooltip)
        return "What the reticle does when you aim past the screen's edge.";
    case Id::PrimaryScreenSize: // draft tooltip
        return "How large the Primary Screen is.";
    case Id::SecondaryScreenSize: // draft tooltip
        return "How large the Secondary Screen is.";
    case Id::FreeScreenPosition: // draft tooltip
        return "Move the screen anywhere in space instead of locking it to the centre track.";
    case Id::ImmersiveOffset:
        return "Moves the immersive screen to fit your lenses, in every game.";
    case Id::ShowStats:
        return "Shows the stats while you play.";
    case Id::ShareButtons: // draft (the owner's text)
        return "Lets one button press several controls instead of swapping them.";
    case Id::StatsPosition:
        return "Where the stats show: in front of you, or on your left wrist.";
    case Id::Background:
        return "What shows behind the screens.";
    case Id::KeyColor: // AzaharVR passthrough
        return "The colour Virtual Desktop or OBS removes to show your room.";
    case Id::SeeThroughSky:
        return "Shows the Background where the game draws only its sky, so its world sits in "
               "your room.";
    case Id::UseAllCpuCores: // draft
        return std::string("Lets ") + Common::FrameProduct::kShortName +
               " use all 8 of the Frame's CPU cores, the fastest one too.";
    case Id::MenuPausesGame: // draft
        return "Pauses the game while this menu is open.";
    case Id::MenuSounds:
        return "Plays a sound when you point at, switch or toggle a menu control.";
    case Id::DepthOn: // draft
        return "Which DS screens get 3D depth.";
    // Approved by the owner (2026-12-08) unless marked draft.
    case Id::DepthFollows:
        return "Whether 3D stays with a DS screen or moves when you swap them.";
    case Id::LayerDepth:
        return "How far apart the layers are. 0 turns it off.";
    case Id::Ds3dDepth:
        return "How deep a DS game's 3D scenes look.";
    case Id::InvertDepth:
        return "Puts the background in front.";
    case Id::DepthEdges:
        return "What fills the gap at the screen's sides.";
    case Id::StereoStyle: // draft
        return "How the layers are shown in 3D.";
    case Id::DominantEye:
        return "Which eye sees the picture unshifted.";
    case Id::DioramaShadows:
        return "Front layers cast shadows on the ones behind.";
    case Id::DioramaVolume:
        return "Makes the layers thick instead of flat.";
    case Id::DioramaAutoDepth: // draft
        return "Sets each layer's depth from what it shows.";
    case Id::HudDepth:
        return "How far in front of or behind the screen the HUD sits."; // owner 2026-12-09
    case Id::Convergence:
        return "Moves the whole 3D picture closer or farther.";
    case Id::EyeTrackedConvergence:
        return "Puts the 3D focus where you're looking.";
    case Id::HoloWindow: // draft
        return "Moving your head sideways slides near things against far ones, like looking "
               "through a window."; // owner 2026-12-09
    case Id::EyeConvergenceSpeed:
        return "How fast the focus follows your eyes.";
    case Id::StereoDebugTint:
        return "Colours the 3D to check it. Leave it Off to play.";
    case Id::Synthetic3d:
        return "Adds 3D to games that show both eyes the same picture.";
    case Id::CameraZoom:
        return "Shows more of the 3D world. 2D and the HUD stay the same.";
    case Id::Shader: // draft
        return "A filter over the screen, like an LCD grid or a CRT.";
    case Id::BrowseShader: // draft
        return "Picks a RetroArch .slang or .slangp shader file.";
    case Id::ShaderStrength: // draft
        return "How strongly the shader shows over the picture.";
    case Id::CrtCurvature: // draft
        return "How curved the CRT screen looks.";
    case Id::ShaderSecondary: // draft
        return "Runs the shader on the Secondary Screen too.";
    case Id::SuperResolution: // draft
        return "Sharpens or upscales the game's picture.";
    case Id::SuperResolutionSharpness:
        return "How strongly edges are sharpened.";
    case Id::OptimizePreset:
        return "Measures 10 seconds of play, then sets Internal Resolution and Dynamic "
               "Resolution."; // draft
    case Id::MetaSuperResolution:
        return "The Quest's own upscaling and sharpening, done by the headset at almost no GPU "
               "cost.";
    case Id::FrameGen: // draft
        return "Adds frames with Lossless Scaling Frame Generation (LSFG, Performance mode), "
               "from your own Lossless.dll.";
    case Id::FrameGenFlow: // draft
        return "How finely LSFG tracks motion; lower uses less GPU.";
    case Id::ImportLosslessDll: // draft
        return "Copies Lossless.dll from your Lossless Scaling install so Frame Generation can use it.";
    case Id::DioramaShader:
        return "Runs the screen shader on each layer.";
    case Id::ColorCorrection: // draft
        return "Makes the colours look like the original handheld's screen.";
    case Id::GbPalette: // draft
        return "Colour palette for classic monochrome Game Boy games.";
    case Id::GbaMapSplit: // draft
        return "How the map's layers get depth.";
    case Id::FaceButtons:
        return "How A, B, X and Y map to the 3DS.";
    case Id::PcFaceButtons: // AzaharVR (owner-approved 2026-12-01)
        return "How A, B, X and Y map to the 3DS. Alternate puts Y on the right controller and B on "
               "the left, for games where you hold Y while you move, like Super Mario 3D Land.";
    case Id::ControllerType: // AzaharVR pchelp
        return Input::kControllerTypeTip;
    case Id::MotionControls:
        return "The controller or headset that acts as the 3DS gyroscope.";
    case Id::GyroAim: // AzaharFrame kiugyro
        return "Made for Kid Icarus: Uprising with Darkshade's C-Stick & Gyro mod. Direct Aim puts the reticle where you aim. The grip frees it.";
    case Id::GyroSensitivity:
        return "Scales the gyroscope in every game.";
    case Id::TurnZone:
        return "How wide the band is where the camera turns, up to full speed.";
    case Id::TurnSpeed: // AzaharFrame fixa
        return "How fast the camera turns left and right in the Turn Zone.";
    case Id::TurnSpeedVertical:
        return "How fast the camera turns up and down in the Turn Zone.";
    case Id::Recoil:
        return "Haptic feedback in the aiming controller on each shot.";
    case Id::WeaponInHand: // AzaharFrame kiuguns
        return "Shows the weapon Pit holds in place of the aiming controller.";
    case Id::LaserSight:
        return "A red beam from your weapon to where you aim.";
    case Id::MuzzleFlash: // AzaharFrame kiuflash
        return "A flash at your weapon's tip on each shot.";
    case Id::Projectiles:
        return "Your shots fly from your weapon into the screen.";
    case Id::ProjectileSize:
        return "How big your shots look.";
    case Id::ProjectileSpeed:
        return "How fast your shots look as they fly.";
    case Id::RecoilCharged: // AzaharFrame kiufix
        return "How strong the haptic feedback is for a charged shot.";
    case Id::RecoilRapid:
        return "How strong the haptic feedback is for each rapid-fire shot.";
    case Id::WeaponSize:
        return "Game Size matches Pit's weapon. Hand Size shrinks big weapons to fit your hand.";
    case Id::WeaponScale:
        return "Makes the weapon in your hand bigger or smaller.";
    case Id::WeaponOpacity: // AzaharFrame kiuopacity
        return "How solid your weapon looks. Lower lets you see through it.";
    case Id::ProjectileOpacity:
        return "How solid your shots look. Lower lets you see through them.";
    case Id::MuzzleFlashSize: // AzaharFrame kiuweap2
        return "How big the flash at your weapon's tip is.";
    case Id::CalibrateAim:
        return "Optional. Fine-tunes Direct Aim: put the reticle on each target on the Primary Screen and pull the trigger.";
    case Id::KeepOnScreen: // AzaharFrame kiuaim3
        return "Point off the Primary Screen and the reticle stays at its edge; on the ground the camera turns. Point far off to rest.";
    case Id::GripFreesAim:
        return "The aiming controller's grip. Hold: free while held. Toggle: press to free, press again to lock.";
    case Id::TurnZoneFrom:
        return "Where turning starts: the Aim Box, where the C-Stick turns the camera, or the Primary Screen's edge.";
    case Id::ShowControllers:
        return "Shows the controllers in VR.";
    case Id::ControllersInFront: // AzaharFrame ctrlfront
        return "Shows the controllers in front of a screen when they are nearer to you than it.";
    case Id::WindowScale:
        return std::string("The size of text and buttons in ") + // owner 2026-12-09
               Common::FrameProduct::kShortName + "'s window.";
    case Id::Depth3d:
        return Immersive::Names::kDepth3dTip; // AzaharFrame natural
    case Id::InternalResolution: // AzaharFrame menuux
        return "How sharp the game is drawn. Higher needs more of the GPU.";
    case Id::DynamicResolution:
        return "Lowers the resolution a step while the GPU cannot keep up.";
    case Id::TextureFilter: // draft
        return "Upscales the game's textures with a filter.";
    case Id::AsyncShaders: // draft: the change needs a restart (its toast says so)
        return "Builds new effects in the background to cut stutter, from the next time the game starts.";
    case Id::AccurateImageCopies: // AzaharFrame accxfer
        return "Fixes flickering, shimmering or glow glitches in some games.";
    case Id::FastForwardSpeed:
        // AzaharVR: the controllers in use (in VR the active scheme already follows Controllers).
        return Input::PcControlsInUse(0)
                   ? "How fast Menu + Right Trigger runs the game."
                   : "How fast View + Right Trigger runs the game.";
    case Id::FastForwardAudio:
        return "How the sound plays while fast forwarding."; // owner 2026-12-09: choices have their own
    case Id::ImmersiveMode:
        return "Wide draws a wider view that stays in the room: turn your head to look around "
               "it. Full also moves the game camera with your head.";
    case Id::MarginX: // AzaharFrame fovaxis
        return ::FrameXr::Immersive::Names::kRenderMarginHorizontalTip;
    case Id::MarginY:
        return ::FrameXr::Immersive::Names::kRenderMarginVerticalTip;
    case Id::FillView: // AzaharFrame fovaxis
        return ::FrameXr::Immersive::Names::kFillViewTip;
    case Id::GameFov:
        return "The game camera's vertical field of view.";
    case Id::CameraPullback: // draft
        return "Moves the camera closer or farther in Full (6DoF).";
    case Id::MatchCamera: // approved by the owner 2026-12-08
        return "Lines the game's view up with your head.";
    case Id::ScaleX:
        return ::FrameXr::Immersive::Names::kHorizontalScaleTip;
    case Id::ScaleY:
        return ::FrameXr::Immersive::Names::kVerticalScaleTip;
    case Id::HudSpacingX: // AzaharFrame hudmove
        return ::FrameXr::Immersive::Names::kHudSpacingHorizontalTip;
    case Id::HudSpacingY:
        return ::FrameXr::Immersive::Names::kHudSpacingVerticalTip;
    case Id::ScaleMode: // AzaharFrame fovscale
        return ::FrameXr::Immersive::Names::kScaleModeTip;
    case Id::WorldScale:
        return Immersive::Names::WorldScaleTip(Input::PcControlsInUse(0)); // AzaharFrame natural
    case Id::FollowScreen:
        return Immersive::Names::kFollowScreenTip;
    case Id::MotionClarity: // AzaharFrame flash; fixa: where each row works
        return Immersive::Names::kMotionClarityTip;
    case Id::MotionClarityNormal:
        return Immersive::Names::kMotionClarityNormalTip;
    case Id::MatchBottom: // AzaharFrame fixa
    case Id::MatchBottomNormal:
        return Immersive::Names::kMatchBottomTip;
    case Id::ScreenAsPanel: // AzaharFrame projdef
        return Immersive::Names::kScreenAsPanelTip;
    case Id::RefreshRate: // AzaharVR
        return Immersive::Names::kRefreshRateTip;
    case Id::FoveatedRendering: // AzaharVR foveation
        return Immersive::Names::kFoveatedRenderingTip;
    case Id::FoveationInnerRadius:
        return Immersive::Names::kFoveationInnerRadiusTip;
    case Id::FoveationMiddleRadius:
        return Immersive::Names::kFoveationMiddleRadiusTip;
    case Id::FoveationMiddleRate:
        return Immersive::Names::kFoveationMiddleRateTip;
    case Id::FoveationOuterRate:
        return Immersive::Names::kFoveationOuterRateTip;
    case Id::KiuBottomScreen: // AzaharFrame kiu131 (angels_aim_tab.h)
        return kBottomScreenTip;
    case Id::KiuBottomSize:
        return kBottomScreenSizeTip;
    case Id::WristScreenSize: // AzaharVR
        return kWristScreenSizeTip;
    case Id::KiuBottomOpacity:
        return kBottomScreenOpacityTip;
    case Id::WristScreenOpacity: // AzaharVR
        return kWristScreenOpacityTip;
    case Id::KiuBottomReset:
        return kBottomScreenResetTip;
    case Id::WristSide:
        return kWristSideTip;
    case Id::KiuWristAngle: // AzaharFrame kiu140
        return kKiuWristAngleTip;
    case Id::WristScreenAngle: // AzaharVR
        return kWristScreenAngleTip;
    case Id::KiuWristAlong: // AzaharFrame kiu140
        return kKiuWristAlongTip;
    case Id::WristScreenAlong: // AzaharVR
        return kWristScreenAlongTip;
    case Id::KiuCutscenes: // AzaharFrame kiu140
        return kKiuCutscenesTip;
    case Id::KiuHud: // AzaharFrame kiu140
        return kKiuHudTip;
    case Id::KiuHudSize: // AzaharFrame kiu140
        return kKiuHudSizeTip;
    case Id::KiuHudOpacity: // AzaharFrame kiuhs3a
        return kKiuHudOpacityTip;
    case Id::KiuArm: // AzaharFrame kiu140
        return kKiuArmTip;
    case Id::KiuHudLinked: // AzaharFrame kiu140
        return kKiuHudLinkedTip;
    case Id::KiuHudAcross: // AzaharFrame kiu140
        return kKiuHudAcrossTip;
    case Id::KiuHudHeight: // AzaharFrame kiu140
        return kKiuHudHeightTip;
    case Id::KiuBarAcross: // AzaharFrame kiu140
        return kKiuBarAcrossTip;
    case Id::KiuBarHeight: // AzaharFrame kiu140
        return kKiuBarHeightTip;
    case Id::KiuScoreAcross: // AzaharFrame kiu140
        return kKiuScoreAcrossTip;
    case Id::KiuScoreHeight: // AzaharFrame kiu140
        return kKiuScoreHeightTip;
    case Id::KiuSubtitleHeight: // AzaharFrame kiu140
        return kKiuSubtitleHeightTip;
    case Id::KiuSubtitleSize: // AzaharFrame kiu140
        return kKiuSubtitleSizeTip;
    case Id::KiuPowerMenu: // AzaharFrame kiuaim
        return kKiuPowerMenuTip;
    case Id::KiuPowerMenuAcross:
        return kKiuPowerMenuAcrossTip;
    case Id::KiuPowerMenuHeight:
        return kKiuPowerMenuHeightTip;
    case Id::KiuPowerMenuOpacity:
        return kKiuPowerMenuOpacityTip;
    case Id::KiuStickClick: // AzaharFrame kiucam
        return kKiuStickClickTip;
    case Id::Kiu60Fps: // AzaharFrame kiu60
        return kKiu60FpsTip;
    case Id::Pd3dsCamera:
        return kPd3dsCameraTip;
    case Id::Pd3dsCompanion:
        return kPd3dsCompanionTip;
    case Id::Pd3dsCompanionLocation:
        return kPd3dsCompanionWhereTip;
    case Id::PdCompanionFlat:
        return kPdCompanionFlatTip;
    case Id::Pd3dsZoom:
        return kPd3dsZoomTip;
    case Id::KiuHideOffHand: // AzaharFrame kiuhands
        return kKiuHideOffHandTip;
    case Id::KiuTalkPortraits: // AzaharFrame kiuaim
        return kKiuTalkPortraitsTip;
    case Id::KiuBottomHudHearts: // AzaharFrame kiuhud2
        return kKiuBottomHudHeartsTip;
    case Id::KiuBottomHudItems:
        return kKiuBottomHudItemsTip;
    case Id::KiuBottomHudPopup:
        return kKiuBottomHudPopupTip;
    case Id::KiuTalkPortraitsOpacity:
        return kKiuTalkPortraitsOpacityTip;
    case Id::KiuPortraitsLinked:
        return kKiuPortraitsLinkedTip;
    case Id::KiuPortraitsAcross:
        return kKiuPortraitsAcrossTip;
    case Id::KiuPortraitsHeight:
        return kKiuPortraitsHeightTip;
    case Id::KiuReticleSize:
        return kReticleSizeTip;
    case Id::KiuMarkerSize: // AzaharVR
        return kMarkerSizeTip;
    case Id::KiuOverShoulder: // AzaharFrame kiu133
        return kGameCameraOffered ? kCameraTipGame : kCameraTip;
    case Id::KiuPitOpacity:
        return kPitOpacityTip;
    case Id::KiuSnapTurn:
        return kTurningTip;
    case Id::Autosave: // AzaharFrame autosave
        return "Saves on its own as you play, when this menu opens and when the game closes.";
    case Id::AutosaveEvery:
        return "Minutes of play between autosaves.";
    case Id::AutosaveKeep:
        return "How many autosaves the game keeps. The oldest go.";
    case Id::GbaSolarLevel:
        return "Simulated sunlight level for games with a solar sensor.";
    case Id::DsConsoleMode: // draft: the change needs a restart (its toast says so)
        return "Automatic picks DS or DSi to suit the game, from the next time it starts.";
    case Id::SecondScreen:
        return "What the Secondary Screen shows.";
    case Id::GamesSearch: // AzaharVR: the Games tab
        return GamesProposed::kSearch;
    case Id::GamesSort:
        return GamesProposed::kSort;
    case Id::GamesAddFolder:
        return "Add Folder";
    case Id::DownloadGameCovers:
        return Common::CoverText::kSettingTip;
    case Id::DownloadThumbnails:
        return Common::CoverText::kDownloadTip;
    case Id::AllowGameEditing:
        return "Lets PokeDaisy edit your game. Backs up your save first.";
    case Id::RotatePages:
        return "The Secondary Screen's pages turn on their own.";
    case Id::TurnPage:
        return "Show the Secondary Screen's next page.";
    case Id::MapRefresh:
        return "How often the map is drawn again.";
    case Id::PokeHudUpscaling: // draft
        return "Filter that upscales PokeDaisy's 400x240 HUD to the screen's resolution.";
    case Id::AutoRun:
        return "Walk and you run.";
    case Id::RunIndoors:
        return "Run inside buildings too.";
    case Id::WildEncounters: // draft
        return "Lets wild Pokémon appear.";
    case Id::ReusableTms:
        return "A TM stays in the bag after it is used.";
    case Id::InstantText:
        return "Text appears all at once.";
    case Id::TradeEvolutions:
        return "Pokémon that evolve by trading can evolve from their page.";
    case Id::PokeHud:
        return "PokeDaisy's HUD over the Primary Screen.";
    case Id::PokeDarkMode:
        return "Dark pages on the Secondary Screen.";
    case Id::BattleInfo:
        return "Details and suggestions in battles.";
    case Id::BattleHints:
        return "How well each move works.";
    case Id::OneTapMoves:
        return "Pick a move without opening Fight first.";
    case Id::BattleStyle:
        return "The look of the battle buttons.";
    case Id::QuickMenuStyle:
        return "The shape of PokeDaisy's quick menu.";
    case Id::DsTouchEnabled:
        return "Point at the Secondary Screen to touch it.";
    case Id::DsMicBlow: // draft
        return "Blows into the DS microphone.";
    case Id::DsLidToggle: // draft
        return "Closes the DS lid; games that support it go to sleep.";
    case Id::DsScreenRotation: // draft
        return "Turns the DS screens for games you hold like a book.";
    case Id::DsPrimaryScreen: // AzaharVR ds-follow3d, approved by the owner 2026-12-01
        return "Which DS screen is the Primary Screen.";
    case Id::ImportSave: // draft
        return "Uses a save file you already have for this game.";
    default:
        return {};
    }
}

Lock StereoStyleLock(const MenuModel& m) {
    return Common::AltCore::IsDs(m.core.kind) && m.internal_resolution != 1 && m.stereo_style == 0
               ? Lock::DioramaAt1x
               : Lock::None;
}

std::string ExplainLock(Lock lock) {
    switch (lock) {
    case Lock::GameValue:
        return "This game has its own value: choose Per-Game to change it.";
    case Lock::FullOnly:
        return "Only in the Full immersive modes.";
    case Lock::Unavailable:
        return "Not available on this headset.";
    case Lock::AtLowest: // AzaharFrame menuux
        return "Internal Resolution is already 1x, the lowest.";
    case Lock::InPassthrough: // AzaharFrame vis
        return "Off while the Background is Passthrough.";
    case Lock::BackgroundBlack: // AzaharVR passthrough
        return "Choose Passthrough or Chroma Key for the Background.";
    case Lock::AutosaveOff: // AzaharFrame autosave
        return "Turn on Autosave to change it.";
    case Lock::EditingOff:
        return "Turn on Allow Game Editing to change it.";
    case Lock::NoGameValues: // AzaharFrame reticle
        return "Nothing on this tab is set for this game.";
    case Lock::NoGame:
        return "Per-Game values need a running game.";
    case Lock::DioramaAt1x:
        return "Diorama needs Internal Resolution 1x on the DS.";
    case Lock::GbcEnhanced:
        return "This game runs in Game Boy Color mode and uses its own colour palettes.";
    default:
        return HostLockText(static_cast<uint8_t>(lock));
    }
}

// AzaharFrame autosave
void DrawAutosavedLabel(Kit& kit, const Rect& r) {
    const float h = r.H();
    kit.Fill(r, h * 0.5f, 0x1C1C22, 0.92f);
    const float icon = h * 0.42f, size = h * 0.34f;
    const std::string text = "Autosaved";
    const float tw = kit.TextWidthSized(size, true, text);
    const float gap = h * 0.12f;
    const float x = r.Cx() - (icon + gap + tw) * 0.5f;
    kit.Icon(x + icon * 0.5f, r.Cy(), icon, Sym::kSave, false, Tok::kOnSurfaceVariant);
    kit.TextSized(x + icon + gap, r.Cy() + kit.CapHeightSized(size, true) * 0.5f, size, true,
                  0xF0F0F5, text);
}

// AzaharFrame menuux
std::string TouchpadSupporting(int value) {
    return value == 1 ? "Press the pad to touch the Secondary Screen. Hold it down to drag."
                      : "Your finger on the pad touches the Secondary Screen.";
}

SliderRange SliderFor(Id id) {
    if (id == Id::GameFov) {
        return {30.0f, 110.0f, 1.0f};
    }
    if (id == Id::CameraZoom) {
        return {100.0f, 160.0f, 5.0f};
    }
    if (id == Id::CameraPullback) {
        return {-100.0f, 300.0f, 5.0f};
    }
    if (id == Id::EyeConvergenceSpeed) {
        return {5.0f, 100.0f, 5.0f};
    }
    if (id == Id::GazeDimAmount) { // 0 to 100 %, steps of 10, 70 the default (owner 2026-12-08)
        return {0.0f, 100.0f, 10.0f};
    }
    if (id == Id::FrameGenFlow) {
        return {25.0f, 100.0f, 5.0f};
    }
    if (id == Id::Depth3d || id == Id::ShaderStrength || id == Id::CrtCurvature ||
        id == Id::SuperResolutionSharpness) {
        return {0.0f, 100.0f, 5.0f};
    }
    if (id == Id::ScaleX || id == Id::ScaleY) { // AzaharFrame kiu, fov100: -100 to +100 %
        constexpr float kMax = static_cast<float>(Immersive::Layout::kMaxScalePercent);
        return {-kMax, kMax, static_cast<float>(Immersive::Layout::kScaleStepPercent)};
    }
    if (id == Id::HudSpacingX || id == Id::HudSpacingY) { // AzaharFrame hudmove: 0 to 150 %
        return {static_cast<float>(VideoCore::HudSpacing::kMinSpacing),
                static_cast<float>(VideoCore::HudSpacing::kMaxSpacing), 1.0f};
    }
    if (id == Id::Convergence) {
        return {static_cast<float>(-VideoCore::HudSpacing::kMaxConvergence),
                static_cast<float>(VideoCore::HudSpacing::kMaxConvergence), 5.0f};
    }
    if (id == Id::HudDepth) {
        return {static_cast<float>(VideoCore::HudSpacing::kMinHudDepth),
                static_cast<float>(VideoCore::HudSpacing::kMaxHudDepth), 5.0f};
    }
    if (id == Id::FoveationInnerRadius) { // AzaharVR foveation: 10 to 80 %
        return {10.0f, 80.0f, 5.0f};
    }
    if (id == Id::FoveationMiddleRadius) { // AzaharVR foveation: 20 to 100 %
        return {20.0f, 100.0f, 5.0f};
    }
    if (id == Id::WorldScale) { // AzaharFrame natural: Layout::kWorldScaleStops' indexes
        return {0.0f, static_cast<float>(Immersive::Layout::kWorldScaleStops.size() - 1), 1.0f};
    }
    if (id == Id::ScreenCurve || id == Id::MarginX || id == Id::MarginY) { // OptionsFor's stops
        return {0.0f, static_cast<float>(OptionsFor(id).size() - 1), 1.0f};
    }
    if (id == Id::CursorSpeed) { // AzaharFrame padsui: five steps, Normal in the middle
        return {0.0f, 4.0f, 1.0f};
    }
    if (id == Id::AutosaveEvery) { // AzaharFrame autosave: kAutosaveEvery's stops
        return {0.0f, 4.0f, 1.0f};
    }
    if (id == Id::AutosaveKeep) {
        return {1.0f, 10.0f, 1.0f};
    }
    if (id == Id::ReticleSpeed) { // AzaharFrame reticle: 0.5x to 4.0x in tenths
        return {5.0f, 40.0f, 1.0f};
    }
    if (id == Id::GyroSensitivity || id == Id::TurnSpeed ||
        id == Id::TurnSpeedVertical) { // AzaharFrame kiugyro: 0.2x to 4.0x (fixa: both turns)
        return {2.0f, 40.0f, 1.0f};
    }
    if (id == Id::TurnZone) { // AzaharFrame kiugyro: 0 to 30 %
        return {0.0f, 30.0f, 1.0f};
    }
    if (id == Id::RecoilCharged || id == Id::RecoilRapid) { // AzaharFrame kiufix: 0 to 100 %
        return {0.0f, 100.0f, 10.0f};
    }
    if (id == Id::ProjectileSize || id == Id::ProjectileSpeed) { // AzaharFrame kiuflash
        return {50.0f, 200.0f, 10.0f};
    }
    if (id == Id::WeaponScale) { // AzaharFrame kiufix: 50 to 150 %
        return {50.0f, 150.0f, 10.0f};
    }
    if (id == Id::WeaponOpacity || id == Id::ProjectileOpacity) { // AzaharFrame kiuopacity
        return {20.0f, 100.0f, 10.0f};
    }
    if (id == Id::MuzzleFlashSize) { // AzaharFrame kiuweap2: 50 to 300 %
        return {50.0f, 300.0f, 10.0f};
    }
    if (id == Id::PrimaryScreenSize) { // 50 to 1000 %
        return {50.0f, 1000.0f, 10.0f};
    }
    if (id == Id::SecondaryScreenSize) { // 25 to 1000 % (5% steps so 100% and 1000% are exact)
        return {25.0f, 1000.0f, 5.0f};
    }
    if (id == Id::KiuBottomSize || id == Id::WristScreenSize) { // AzaharFrame kiu131: 50 to 200 %
        return {50.0f, 200.0f, 10.0f};
    }
    if (id == Id::KiuBottomOpacity || id == Id::WristScreenOpacity || id == Id::KiuTalkPortraitsOpacity ||
        id == Id::KiuPowerMenuOpacity || id == Id::KiuHudOpacity) { // 20 to 100 %, as Weapon Opacity
        return {20.0f, 100.0f, 10.0f};
    }
    if (id == Id::KiuPitOpacity) { // AzaharFrame kiu133: 20 to 100 %, as the other opacities
        return {20.0f, 100.0f, 10.0f};
    }
    if (id == Id::KiuWristAngle || id == Id::WristScreenAngle) { // AzaharFrame kiu140
        return {0.0f, 360.0f, 5.0f};
    }
    if (id == Id::KiuWristAlong) { // AzaharFrame kiu140
        return {-12.0f, 25.0f, 1.0f};
    }
    if (id == Id::WristScreenAlong) { // AzaharVR: Arm Position (vis/wrist_screen.h)
        return {-12.0f, 12.0f, 1.0f};
    }
    if (id == Id::KiuHudSize) { // AzaharFrame kiu140
        return {40.0f, 200.0f, 10.0f};
    }
    if (id == Id::KiuHudAcross) { // AzaharFrame kiu140
        return {-40.0f, 40.0f, 1.0f};
    }
    if (id == Id::KiuHudHeight) { // AzaharFrame kiu140
        return {-40.0f, 40.0f, 1.0f};
    }
    if (id == Id::KiuBarAcross) { // AzaharFrame kiu140
        return {-40.0f, 40.0f, 1.0f};
    }
    if (id == Id::KiuBarHeight) { // AzaharFrame kiu140
        return {-40.0f, 40.0f, 1.0f};
    }
    if (id == Id::KiuScoreAcross) { // AzaharFrame kiu140
        return {-40.0f, 40.0f, 1.0f};
    }
    if (id == Id::KiuPowerMenuAcross || id == Id::KiuPowerMenuHeight ||
        id == Id::KiuPortraitsAcross || id == Id::KiuPortraitsHeight) { // AzaharFrame kiuaim
        return {-40.0f, 40.0f, 1.0f};
    }
    if (id == Id::KiuScoreHeight) { // AzaharFrame kiu140
        return {-40.0f, 40.0f, 1.0f};
    }
    if (id == Id::KiuSubtitleHeight) { // AzaharFrame kiu140
        return {-40.0f, 40.0f, 1.0f};
    }
    if (id == Id::KiuSubtitleSize) { // AzaharFrame kiu140
        return {50.0f, 250.0f, 1.0f};
    }
    if (id == Id::KiuReticleSize) { // 30 to 150 %
        return {30.0f, 150.0f, 10.0f};
    }
    if (id == Id::KiuMarkerSize) { // AzaharVR: Off (15), then 20 to 100 %
        return {15.0f, 100.0f, 5.0f};
    }
    if (id == Id::GbaSolarLevel) {
        return {0.0f, 10.0f, 1.0f};
    }
    if (id == Id::ScreenGap) {
        return {0.0f, 20.0f, 1.0f};
    }
    if (id == Id::LayerDepth) {
        return {0.0f, static_cast<float>(Common::LayerDepth::kMaxLevel), 1.0f};
    }
    if (id == Id::Ds3dDepth) {
        return {0.0f, 100.0f, 5.0f};
    }
    return {};
}

float MenuLayout::SliderAt(Id id, float x) const {
    for (const SliderTrack& s : sliders) {
        if (s.id == id) {
            // As Kit::Slider places the handle (4 dp wide, centred on the value).
            return std::clamp((x - s.x0 - 2.0f) / std::max(1.0f, s.x1 - s.x0 - 4.0f), 0.0f, 1.0f);
        }
    }
    return -1.0f;
}

State TabMenu::StateOf(const MenuView& view, Target t, bool enabled) const {
    if (!enabled) {
        return State::Disabled;
    }
    if (view.pressed == t) {
        return State::Pressed;
    }
    if (view.hover == t) {
        return State::Hover;
    }
    return State::Rest;
}

void TabMenu::AddHit(const Rect& r, Target t, const Rect& clip) {
    const Rect c{std::max(r.x0, clip.x0), std::max(r.y0, clip.y0), std::min(r.x1, clip.x1),
                 std::min(r.y1, clip.y1)};
    if (c.x1 > c.x0 && c.y1 > c.y0) {
        layout.hits.push_back({c, t});
    }
}

Target MenuLayout::HitTest(float x, float y) const {
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        if (it->r.Contains(x, y)) {
            return it->t;
        }
    }
    return {};
}

void TabMenu::Draw(Kit& kit, const MenuModel& model, const MenuView& view) {
    layout = {};
    anchors.clear();
    const Rect panel{0, 0, kPanelW, kPanelH};
    kit.Fill(panel, kPanelRadius, Tok::kSurfaceContainer);
    DrawRail(kit, model, view);
    const Rect pane{kRailW, kPaneMargin, kPanelW - kPaneMargin, kPanelH - kPaneMargin};
    kit.Fill(pane, kPaneRadius, Tok::kSurface);
    switch (view.tab) {
    case Tab::Main:
        if (view.page == Page::Tabs) {
            DrawMain(kit, model, view, pane);
        } else {
            DrawSlots(kit, model, view, pane);
        }
        break;
    case Tab::Stats:
        DrawStats(kit, model, view, pane);
        break;
    case Tab::Controls:
        DrawControls(kit, model, view, pane);
        break;
    case Tab::Mods: // AzaharFrame cheatstab
        DrawMods(kit, model, view, pane);
        break;
    case Tab::Homebrew: // AzaharFrame ui3
        DrawHomebrew(kit, model, view, pane);
        break;
    case Tab::Games: // AzaharVR
        DrawGames(kit, model, view, pane);
        break;
    case Tab::Host:
        if (model.host_page) {
            const HostPage& page = *model.host_page;
            const auto hit_in = [&](const Rect& clip) {
                return [this, &page, clip](const Rect& r, int item) {
                    AddHit(r, {Id::HostItem, item}, clip);
                    anchors.push_back(
                        {Id::HostItem, r.x0, r.y0, Lock::None, item, r.Cx(), page.Tip(item)});
                };
            };
            page.Draw(kit, view, pane, hit_in(pane));
            if (page.list_h > 0.0f) {
                const Rect list{pane.x0, pane.y0 + page.list_top, pane.x1, pane.y1 - 8.0f};
                // Whole rows, as the Settings tab's
                layout.max_scroll = std::max(
                    0.0f, std::ceil((page.list_h - list.H()) / page.list_row_h) * page.list_row_h);
                layout.scroll_step = page.list_row_h;
                const float scroll = std::clamp(view.scroll[static_cast<std::size_t>(Tab::Host)],
                                                0.0f, layout.max_scroll);
                kit.Clip(list);
                page.DrawList(kit, view, list, scroll, hit_in(list));
                kit.ClearClip();
                DrawScrollbar(kit, view, list, pane.x1, page.list_h, layout.max_scroll, scroll);
            }
        }
        break;
    default:
        DrawRows(kit, model, view, pane);
        break;
    }
    if (model.notice.kind != ModsDialogKind::None) { // AzaharFrame savestate: over everything
        DrawModsDialog(kit, model.notice, view);
        return;
    }
    if (view.angels_intro) { // AzaharFrame kiuweap2: "Angel's Aim Is On"
        DrawModsDialog(kit, AngelsIntroDialog(model), view);
        return;
    }
    DrawTooltip(kit, model, view, pane);
}

bool TabShown(Tab tab, const MenuModel& model) {
    if (tab == Tab::Host && !model.host_page) {
        return false;
    }
    return tab == Tab::Games ? GamesTabApplies(model.games.list) : TabApplies(tab, model.core);
}

std::vector<Tab> RailTabs(const MenuModel& model) {
    std::vector<Tab> tabs;
    for (const Tab tab : kRailOrder) {
        if (TabShown(tab, model)) {
            tabs.push_back(tab);
        }
    }
    return tabs;
}

void TabMenu::DrawRail(Kit& kit, const MenuModel& model, const MenuView& view) {
    const std::vector<Tab> shown_tabs = RailTabs(model); // AzaharVR: the console's own, and Games
    const float count = static_cast<float>(shown_tabs.size());
    const float item_h = kRailItemH * count > kPanelH ? kRailItemSmallH : kRailItemH;
    float y = (kPanelH - item_h * count) * 0.5f;
    const Rect all{0, 0, kPanelW, kPanelH};
    for (const Tab tab : shown_tabs) {
        const int i = static_cast<int>(tab);
        const Rect r{0.0f, y, kRailW, y + item_h};
        const Target t{Id::TabButton, i};
        const bool active = static_cast<int>(view.tab) == i;
        // (a DS game with PokeDaisy's segment keeps the name Mods)
        const bool host = tab == Tab::Host && model.host_page;
        const std::string label = host ? model.host_page->label
                                  : static_cast<Tab>(i) == Tab::Mods && !model.core.has_mods &&
                                          !model.mods.pokedaisy.shown
                                      ? "Cheats"
                                      : kTabs[static_cast<std::size_t>(i)].label;
        kit.RailItem(r, host ? model.host_page->icon : kTabs[static_cast<std::size_t>(i)].icon, label,
                     active, StateOf(view, t));
        if (tab == Tab::Games) {
            DrawGamesIcon(kit, r.Cx(), r.Cy() - 11.8f, active); // where RailItem has its symbol
        }
        if (GamesFocused(model, view) == t) { // the Games tab's focus
            kit.Stroke({r.x0 + 4.0f, r.y0 + 1.0f, r.x1 - 4.0f, r.y1 - 1.0f}, 16.0f, 3.0f,
                       Tok::kPrimary);
        }
        AddHit(r, t, all);
        y += item_h;
    }
}

void TabMenu::DrawMain(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane) {
    const Rect c{pane.x0 + kPad, pane.y0 + kPad, pane.x1 - kPad, pane.y1 - kPad};
    float y = c.y0;
    if (!model.game_title.empty()) {
        kit.Text(c.x0, y + 28.0f, Type::Headline, Tok::kOnSurface,
                 kit.Fit(Type::Headline, model.game_title, c.W()));
        y += 52.0f;
    }
    const Rect cont{c.x0, y, c.x1, y + 64.0f};
    kit.Button(cont, ButtonStyle::Filled, Sym::kPlayArrow, LabelFor(Id::Continue),
               StateOf(view, {Id::Continue}), Type::Title);
    AddHit(cont, {Id::Continue}, pane);
    y = cont.y1 + 20.0f;

    // AzaharFrame menuux: eight tiles, four to a row, and Switch to Flat under them as wide as
    // Continue (the same button ends the Settings tab).
    struct TileDef {
        Id id;
        char32_t icon;
        ButtonStyle style;
    };
    const std::array<TileDef, 8> tiles{{
        {Id::QuickSave, Sym::kSave, ButtonStyle::Tonal},
        {Id::QuickLoad, Sym::kHistory, ButtonStyle::Tonal},
        {Id::SaveState, Sym::kSaveAs, ButtonStyle::Tonal},
        {Id::LoadState, Sym::kFolderOpen, ButtonStyle::Tonal},
        {Id::Screenshot, Sym::kPhotoCamera, ButtonStyle::Tonal},
        {Id::Restart, Sym::kRestartAlt, ButtonStyle::Tonal},
        {Id::AzaharWindow, Sym::kOpenInNew, ButtonStyle::Tonal},
        {Id::CloseGame, Sym::kClose, ButtonStyle::Danger},
    }};
    const float gap = 12.0f;
    const Rect flat{c.x0, c.y1 - 56.0f, c.x1, c.y1};
    const bool flat_ok = RowApplies(Id::SwitchToFlat, model.core);
    kit.Button(flat, ButtonStyle::Tonal, Sym::kTv, LabelFor(Id::SwitchToFlat),
               StateOf(view, {Id::SwitchToFlat}, flat_ok), Type::Title);
    if (flat_ok) {
        AddHit(flat, {Id::SwitchToFlat}, pane);
    }
    constexpr int kColumns = 4;
    const float tw = (c.W() - gap * (kColumns - 1)) / kColumns;
    const float th = (flat.y0 - gap - y - gap) / 2.0f;
    for (std::size_t i = 0; i < tiles.size(); i++) {
        const float x = c.x0 + static_cast<float>(i % kColumns) * (tw + gap);
        const float ty = y + static_cast<float>(i / kColumns) * (th + gap);
        const Rect r{x, ty, x + tw, ty + th};
        if (HostLeavesOut(tiles[i].id, model.core)) { // its place stays empty
            continue;
        }
        const Lock lock = model.locked[static_cast<std::size_t>(tiles[i].id)];
        const bool enabled = lock == Lock::None &&
                             (tiles[i].id != Id::QuickLoad || model.quick_load_available);
        kit.Tile(r, tiles[i].style, tiles[i].icon, LabelFor(tiles[i].id),
                 StateOf(view, {tiles[i].id}, enabled));
        if (enabled || lock != Lock::None) { // a locked one says why
            AddHit(r, {tiles[i].id}, pane);
        }
        if (lock != Lock::None) {
            anchors.push_back({tiles[i].id, r.x0, r.y0, lock, -1, r.Cx()});
        }
    }
}

// The Main tab's Save State and Load State: the slots of the game, two columns of five.
void TabMenu::DrawSlots(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane) {
    const Rect c{pane.x0 + kPad, pane.y0 + kPad, pane.x1 - kPad, pane.y1 - kPad};
    const bool saving = view.page == Page::SaveSlots;
    const Rect back{c.x0 - 4.0f, c.y0, c.x0 + 44.0f, c.y0 + 48.0f};
    kit.StateLayer(back, 24.0f, Tok::kOnSurfaceVariant, StateOf(view, {Id::SlotsBack}));
    kit.Icon(back.Cx(), back.Cy(), 24.0f, Sym::kArrowBack, false, Tok::kOnSurfaceVariant);
    AddHit(back, {Id::SlotsBack}, pane);
    kit.TextMid(back.x1 + 12.0f, back.Cy(), Type::Headline, Tok::kOnSurface,
                LabelFor(saving ? Id::SaveState : Id::LoadState));
    float top = back.y1 + 16.0f;
    const float gap = 12.0f;
    float bottom = c.y1;
    Rect card{};
    if (!saving) {
        // AzaharFrame autosave: the Autosave card over the slots (owner's Option B), and after an
        // autosave was loaded the Undo Load snackbar under them.
        if (RowApplies(Id::AutosaveCard, model.core)) {
            card = {c.x0, top, c.x1, top + kAutosaveCardH};
            DrawAutosaveCard(kit, model, view, card, pane);
            top = card.y1 + gap;
        }
        if (!model.undo_load.empty()) {
            bottom = DrawActionSnackbar(kit, view, pane, model.undo_load, Id::UndoLoad, c.y1);
        }
    }
    // With the snackbar too the rows keep 48 dp: 10 dp between them then.
    const float row_gap = !saving && !model.undo_load.empty() ? 10.0f : gap;
    const float cw = (c.W() - gap) * 0.5f;
    const float rh = (bottom - top - row_gap * 4.0f) / 5.0f;
    for (int i = 0; i < kSlots; i++) {
        const int slot = i + 1;
        std::string time;
        bool other = false; // AzaharFrame savestate: from another build: dimmed, still tappable
        for (const SaveSlot& s : model.save_slots) {
            if (s.slot == slot) {
                time = s.time;
                other = s.other;
            }
        }
        const bool empty = time.empty();
        const bool enabled = saving || !empty;
        const float x = c.x0 + static_cast<float>(i / 5) * (cw + gap);
        const float y = top + static_cast<float>(i % 5) * (rh + row_gap);
        const Rect r{x, y, x + cw, y + rh};
        const Target t{Id::Slot, slot};
        const State st = StateOf(view, t, enabled);
        // AzaharFrame savestate: another build's state is dimmed less than an empty slot: it
        // still loads (after Load Anyway's question)
        const float op = !enabled ? kDisabledContent : other ? 0.62f : 1.0f;
        kit.Fill(r, 16.0f, Tok::kSurfaceContainerHigh, enabled ? 1.0f : 0.5f);
        kit.StateLayer(r, 16.0f, Tok::kOnSurface, st);
        kit.TextMid(r.x0 + 20.0f, r.Cy(), Type::Label, Tok::kOnSurface,
                    "Slot " + std::to_string(slot), 0, op);
        kit.TextMid(r.x1 - 20.0f, r.Cy(), Type::Body, Tok::kOnSurfaceVariant,
                    empty ? std::string("Empty") : time, 2, op);
        if (enabled) {
            AddHit(r, t, pane);
        }
    }
    if (!saving && view.open_menu == Id::AutosaveCard) {
        DrawAutosaveList(kit, model, view, card);
    }
}

// AzaharFrame autosave: an autosave's picture (an icon when it has none), 5:3.
static void AutosavePictureIn(Kit& kit, const Rect& r, const AutosaveCard* a, uint32_t icon_rgb) {
    if (a && a->picture && a->picture->w > 0 &&
        a->picture->rgba.size() >= static_cast<std::size_t>(a->picture->w * a->picture->h * 4)) {
        kit.Image(a->picture->rgba.data(), a->picture->w, a->picture->h, r);
        return;
    }
    kit.Fill(r, 8.0f, Tok::kSurfaceContainerHighest);
    kit.Icon(r.Cx(), r.Cy(), 28.0f, Sym::kHistory, false, icon_rgb);
}

// AzaharFrame autosave: Load State's card. On: the newest autosave ("Autosave · 3 Minutes Ago",
// its time at the right); Keep 1 loads it, more opens the list (a drop-down arrow). Off: "Autosave:
// Off" and a Settings button to the Saves rows.
void TabMenu::DrawAutosaveCard(Kit& kit, const MenuModel& model, const MenuView& view,
                               const Rect& r, const Rect& pane) {
    const uint32_t on_rgb = Tok::kOnSecondaryContainer;
    const bool open = view.open_menu == Id::AutosaveCard;
    const AutosaveCard* newest = model.autosaves.empty() ? nullptr : &model.autosaves.front();
    const bool tappable = model.autosave && newest != nullptr;
    kit.Fill(r, 16.0f, Tok::kSecondaryContainer, model.autosave && !newest ? 0.5f : 1.0f);
    if (tappable) {
        kit.StateLayer(r, 16.0f, on_rgb, open ? State::Pressed : StateOf(view, {Id::AutosaveCard}));
        AddHit(r, {Id::AutosaveCard}, pane);
    }
    const Rect pic{r.x0 + 12.0f, r.y0 + 8.0f, r.x0 + 12.0f + (r.H() - 16.0f) * 5.0f / 3.0f,
                   r.y1 - 8.0f};
    if (!model.autosave) {
        kit.Icon(pic.Cx(), pic.Cy(), 32.0f, Sym::kHistory, false, on_rgb);
        kit.TextMid(pic.x1 + 16.0f, r.Cy(), Type::Label, on_rgb, "Autosave: Off");
        const std::string& label = LabelFor(Id::AutosaveSettings);
        const float bw = std::max(64.0f, kit.TextWidth(Type::Label, label) + 24.0f);
        const Rect b{r.x1 - 12.0f - bw, r.Cy() - 24.0f, r.x1 - 12.0f, r.Cy() + 24.0f};
        kit.Button(b, ButtonStyle::Text, 0, label, StateOf(view, {Id::AutosaveSettings}));
        AddHit(b, {Id::AutosaveSettings}, pane);
        return;
    }
    if (!newest) {
        // On, and none made yet (the first comes after a minute of play).
        kit.Icon(pic.Cx(), pic.Cy(), 32.0f, Sym::kHistory, false, on_rgb, kDisabledContent);
        kit.TextMid(pic.x1 + 16.0f, r.Cy(), Type::Label, on_rgb, "Autosave · None Yet", 0,
                    kDisabledContent);
        return;
    }
    AutosavePictureIn(kit, pic, newest, on_rgb);
    const float op = newest->other ? 0.62f : 1.0f;
    float right = r.x1 - 20.0f;
    if (model.autosaves.size() > 1) {
        kit.Icon(r.x1 - 28.0f, r.Cy(), 24.0f, Sym::kArrowDropDown, false, on_rgb);
        right = r.x1 - 52.0f;
    }
    const float time_w = kit.TextWidth(Type::Body, newest->time);
    kit.TextMid(right, r.Cy(), Type::Body, on_rgb, newest->time, 2, 0.8f * op);
    kit.TextMid(pic.x1 + 16.0f, r.Cy(), Type::Label, on_rgb,
                kit.Fit(Type::Label, "Autosave \u00b7 " + newest->ago,
                        right - time_w - 16.0f - pic.x1 - 16.0f),
                0, op);
}

// AzaharFrame autosave: the card's list, over the slots: picture, how long ago, the time. Up to
// six in one column at the card's right; more in two columns as wide as the card.
void TabMenu::DrawAutosaveList(Kit& kit, const MenuModel& model, const MenuView& view,
                               const Rect& card) {
    const int n = static_cast<int>(model.autosaves.size());
    if (n == 0) {
        return;
    }
    const int columns = n > 6 ? 2 : 1;
    const int per_column = (n + columns - 1) / columns;
    const float item = kAutosaveItemH, pad = 8.0f;
    const float w = columns == 1 ? std::min(card.W(), 420.0f) : card.W();
    const Rect box{card.x1 - w, card.y1 + 4.0f, card.x1,
                   card.y1 + 4.0f + pad * 2.0f + item * static_cast<float>(per_column)};
    kit.Fill(box, 16.0f, Tok::kSurfaceContainerHigh);
    kit.Stroke(box, 16.0f, 1.0f, Tok::kOutlineVariant);
    const Rect everything{0, 0, kPanelW, kPanelH};
    AddHit(box, {Id::None, kMenuAreaIndex}, everything); // the list's own area eats clicks
    const float cw = (box.W() - 8.0f) / static_cast<float>(columns);
    for (int i = 0; i < n; i++) {
        const AutosaveCard& a = model.autosaves[static_cast<std::size_t>(i)];
        const float x = box.x0 + 4.0f + cw * static_cast<float>(i / per_column);
        const float y = box.y0 + pad + item * static_cast<float>(i % per_column);
        const Rect ir{x, y, x + cw, y + item};
        const Target t{Id::AutosaveEntry, i};
        kit.StateLayer(ir, 12.0f, Tok::kOnSurface, StateOf(view, t));
        const float op = a.other ? 0.62f : 1.0f;
        const float ph = ir.H() - 12.0f;
        const Rect pic{ir.x0 + 12.0f, ir.Cy() - ph * 0.5f, ir.x0 + 12.0f + ph * 5.0f / 3.0f,
                       ir.Cy() + ph * 0.5f};
        AutosavePictureIn(kit, pic, &a, Tok::kOnSurfaceVariant);
        const float clock_w = kit.TextWidth(Type::Body, a.clock);
        kit.TextMid(ir.x1 - 16.0f, ir.Cy(), Type::Body, Tok::kOnSurfaceVariant, a.clock, 2, op);
        kit.TextMid(pic.x1 + 16.0f, ir.Cy(), Type::Label, Tok::kOnSurface,
                    kit.Fit(Type::Label, a.ago, ir.x1 - 16.0f - clock_w - 12.0f - pic.x1 - 16.0f),
                    0, op);
        AddHit(ir, t, everything);
    }
}

void TabMenu::DrawStats(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane) {
    const Rect c{pane.x0 + kPad, pane.y0 + kPad, pane.x1 - kPad, pane.y1 - kPad};
    // Show Stats: a switch row (the whole row toggles it).
    const Lock lock = model.locked[static_cast<std::size_t>(Id::ShowStats)];
    const bool enabled = lock == Lock::None;
    const Rect row{c.x0 - 12.0f, c.y0 - 8.0f, c.x1 + 12.0f, c.y0 - 8.0f + kRowH - 8.0f};
    const State st = StateOf(view, {Id::ShowStats}, enabled);
    kit.StateLayer(row, 16.0f, Tok::kOnSurface, st);
    kit.TextMid(c.x0, row.Cy(), Type::Body, Tok::kOnSurface, LabelFor(Id::ShowStats), 0,
                enabled ? 1.0f : kDisabledContent);
    kit.Switch({c.x0, row.y0, c.x1, row.y1}, model.show_stats, st);
    AddHit(row, {Id::ShowStats, enabled ? -1 : kLabelIndex}, pane);
    anchors.push_back({Id::ShowStats, c.x0, row.y0 + 6.0f, lock});
    // AzaharFrame statspos: Stats Position under it, a label and its two choices.
    // AzaharFrame kiu131: Wrist Side under that (every wrist display), the same way.
    const auto choice_row = [&](Id id, const Rect& at_row, int selected) {
        const Lock at_lock = model.locked[static_cast<std::size_t>(id)];
        const bool at_enabled = at_lock == Lock::None;
        AddHit(at_row, {id, kLabelIndex}, pane);
        anchors.push_back({id, c.x0, at_row.y0 + 6.0f, at_lock});
        kit.TextMid(c.x0, at_row.Cy(), Type::Body, Tok::kOnSurface, LabelFor(id), 0,
                    at_enabled ? 1.0f : kDisabledContent);
        const auto& opts = OptionsFor(id);
        const float w = kit.SegmentedWidth(opts, c.W() * 0.6f);
        const Rect seg{c.x1 - w, at_row.Cy() - kControlH * 0.5f, c.x1,
                       at_row.Cy() + kControlH * 0.5f};
        const int hover = view.hover.id == id ? view.hover.index : -1;
        const int pressed = view.pressed.id == id ? view.pressed.index : -1;
        kit.Segmented(seg, opts, selected, hover, pressed, !at_enabled);
        if (at_enabled) {
            const auto e = kit.SegmentEdges(seg, opts);
            for (int i = 0; i < static_cast<int>(opts.size()); i++) {
                AddHit({e[static_cast<std::size_t>(i)], seg.y0, e[static_cast<std::size_t>(i + 1)],
                        seg.y1},
                       {id, i}, pane);
            }
        }
    };
    // AzaharFrame kiu131: the two choice rows a little tighter, so Version keeps its own row at
    // the bottom.
    const Rect pos_row{row.x0, row.y1, row.x1, row.y1 + kRowH - 16.0f};
    choice_row(Id::StatsPosition, pos_row, model.stats_position);
    const Rect at_row{row.x0, pos_row.y1, row.x1, pos_row.y1 + kRowH - 16.0f};
    choice_row(Id::WristSide, at_row, std::clamp(model.wrist_side, 0, 1));
    kit.Line(c.x0, at_row.y1 + 8.0f, c.x1, at_row.y1 + 8.0f, 1.0f, Tok::kOutlineVariant);

    // AzaharVR statsorder: the stats panel's groups in its order (stats_rows.h), down the left
    // column and on down the right, a thin rule between two groups; Version last. The rows are as
    // tall as fits (kStatRowH at most).
    constexpr float kGroupGap = 12.0f;
    const float col_gap = 40.0f;
    const float cw = (c.W() - col_gap) * 0.5f;
    std::vector<std::pair<std::string, std::string>> version_rows;
    if (!model.version.empty()) {
        version_rows.emplace_back("Version", model.version);
    }
    std::vector<const std::vector<std::pair<std::string, std::string>>*> groups;
    std::size_t total = 0;
    for (const auto& g : model.stats) {
        if (!g.empty()) {
            groups.push_back(&g);
            total += g.size();
        }
    }
    const float top = at_row.y1 + 16.0f;
    const bool none = groups.empty();
    if (none) {
        kit.TextMid(c.x0, top + 16.0f, Type::Body, Tok::kOnSurfaceVariant, "No Stats Yet");
    }
    if (!version_rows.empty()) {
        groups.push_back(&version_rows);
        total += version_rows.size();
    }
    // The left column takes whole groups until it has half the rows.
    std::size_t split = 0, left_rows = 0;
    while (!none && split < groups.size() && 2 * left_rows < total) {
        left_rows += groups[split]->size();
        split++;
    }
    const auto column_rows = [&](std::size_t from, std::size_t to) {
        std::size_t n = 0;
        for (std::size_t i = from; i < to; i++) {
            n += groups[i]->size();
        }
        return n;
    };
    float row_h = kStatRowH;
    for (const auto& [from, to] :
         {std::pair{std::size_t{0}, split}, std::pair{split, groups.size()}}) {
        const std::size_t n = column_rows(from, to);
        if (n > 0) {
            const float gaps = kGroupGap * static_cast<float>(to - from - 1);
            row_h = std::min(row_h, (c.y1 - top - gaps) / static_cast<float>(n));
        }
    }
    const auto column = [&](float x, std::size_t from, std::size_t to) {
        float y = top;
        for (std::size_t i = from; i < to; i++) {
            if (i > from) {
                kit.Line(x, y + kGroupGap * 0.5f, x + cw, y + kGroupGap * 0.5f, 1.0f,
                         Tok::kOutlineVariant);
                y += kGroupGap;
            }
            for (const auto& [label, value] : *groups[i]) {
                const float cy = y + row_h * 0.5f;
                kit.TextMid(x, cy, Type::Body, Tok::kOnSurfaceVariant, label);
                kit.TextMid(x + cw, cy, Type::Value, Tok::kOnSurface, value, 2);
                y += row_h;
            }
        }
    };
    column(c.x0, 0, split);
    column(c.x0 + cw + col_gap, split, groups.size());
}

// AzaharFrame padsui: Edit Controls. The title, Touchpad Touch for a device with a pointer, and
// Done on top; in the middle our drawing of a New 3DS XL with a chip for every 3DS input saying
// what drives it on the selected device, in that device's own names (sticks too: two pushes,
// up then right, give one); at the bottom the devices as Material filter chips and Reset to Default, or,
// while a chip listens, the snackbar "Press a Button…" with Cancel.
namespace {

constexpr float kChipH = 40.0f;
constexpr float kChipRadius = 8.0f;
constexpr float kChipText = 16.0f;
constexpr float kGlyph = 24.0f;
constexpr float kChipPadL = 8.0f;  ///< before the glyph
constexpr float kChipGap = 8.0f;   ///< glyph to text, and between chips
constexpr float kChipPadR = 16.0f; ///< after the text
constexpr float kLeader = 24.0f;   ///< the columns' inner edges to the drawing
/// The longest chip the columns must hold whole (a gamepad's stick clicks are as long).
constexpr const char* kWidestChip = "Right Stick Flipped";

// The chips round the drawing: each column top to bottom, Home, Select and Start under it (nine
// chips in the right column would not keep 48 dp targets).
// (Ordered so no two leader lines cross: ZL over L, its button being further in; B over Y, so
// Y's leader passes under B.)
constexpr std::array<int, 7> kLeftChips{DsButton::ZL,   DsButton::L,     kDsCirclePad, DsButton::Up,
                                        DsButton::Left, DsButton::Right, DsButton::Down};
constexpr std::array<int, 7> kRightChips{DsButton::ZR, DsButton::R, kDsCStick, DsButton::X,
                                         DsButton::A,  DsButton::B, DsButton::Y};
// The mouse (no sticks): six chips a column (Y over B there: with the shorter columns Y's leader
// would cross B's button); Touch Screen in the row under the drawing, its
// leader up into the bottom screen; Open Menu (the VR menu's, not the 3DS's) in the settings row.
constexpr std::array<int, 6> kMouseLeftChips{DsButton::ZL,   DsButton::L,     DsButton::Up,
                                             DsButton::Left, DsButton::Right, DsButton::Down};
constexpr std::array<int, 6> kMouseRightChips{DsButton::ZR, DsButton::R, DsButton::X,
                                              DsButton::A,  DsButton::Y, DsButton::B};
// AzaharVR: the GBA's and the Game Boy's own buttons (a Game Boy has no L and R); Auto Fire leads
// to the button it presses.
constexpr std::array<int, 5> kGbaLeftChips{DsButton::L, DsButton::Up, DsButton::Left,
                                           DsButton::Down, DsButton::Right};
constexpr std::array<int, 5> kGbaRightChips{DsButton::R, DsButton::A, DsButton::X, DsButton::B,
                                            DsButton::Y};
constexpr std::array<int, 4> kGbLeftChips{DsButton::Up, DsButton::Left, DsButton::Down,
                                          DsButton::Right};
constexpr std::array<int, 4> kGbRightChips{DsButton::A, DsButton::X, DsButton::B, DsButton::Y};

bool IsStick(int target) {
    return Remap::IsStick(target);
}

} // namespace

void TabMenu::DrawEditControls(Kit& kit, const MenuModel& model, const MenuView& view,
                               const Rect& pane) {
    static const EditDevice kNoDevice{};
    const EditDevice* sel = model.devices.Selected();
    const EditDevice& dev = sel ? *sel : kNoDevice;
    const bool buttons = HasButtons(dev);
    const bool listening = view.remap.listening >= 0;
    const Rect c{pane.x0 + kPad, pane.y0 + kPad, pane.x1 - kPad, pane.y1 - kPad};

    // ---- Top: title, Touchpad Touch, Done ----
    const float bar_h = kControlH;
    // Material button padding: 16 dp before an icon, 24 after the label (a text button: 12, 16).
    const float done_w = 16.0f + 20.0f + 8.0f + kit.TextWidth(Type::Label, LabelFor(Id::RemapDone)) + 24.0f;
    const Rect done{c.x1 - done_w, c.y0, c.x1, c.y0 + bar_h};
    kit.Button(done, ButtonStyle::Filled, Sym::kCheck, LabelFor(Id::RemapDone),
               StateOf(view, {Id::RemapDone}));
    AddHit(done, {Id::RemapDone}, pane);
    // AzaharFrame padsui: Reset to Default beside Done (the device row has Use This Device).
    float bar_x1 = done.x0 - 8.0f;
    if (buttons) {
        const float reset_w =
            12.0f + 20.0f + 8.0f + kit.TextWidth(Type::Label, LabelFor(Id::RemapReset)) + 16.0f;
        const Rect reset{bar_x1 - reset_w, c.y0, bar_x1, c.y0 + bar_h};
        kit.Button(reset, ButtonStyle::Text, Sym::kRestartAlt, LabelFor(Id::RemapReset),
                   StateOf(view, {Id::RemapReset}));
        AddHit(reset, {Id::RemapReset}, pane);
        bar_x1 = reset.x0 - 8.0f;
    }
    // The device's own setting at the start of the bar, else the title. AzaharFrame keys: the
    // keyboard's Open Menu and Modifier chips (drawn with the others, below).
    const bool keyboard_page = dev.kind == DeviceKind::Keyboard;
    if (keyboard_page) {
        // No title: the chips take its place.
    } else if (!HasPointer(dev)) {
        kit.TextMid(c.x0, c.y0 + bar_h * 0.5f, Type::Title, Tok::kOnSurface, LabelFor(Id::EditControls));
    } else {
        // A touchpad: Touchpad Touch (global). The mouse: its Mouse Mode (AzaharFrame padsui).
        const bool mouse = dev.kind == DeviceKind::Mouse;
        const Id bar_id = mouse ? Id::MouseMode : Id::TouchpadTouch;
        const auto& opts = OptionsFor(bar_id);
        std::string label = LabelFor(bar_id);
        // AzaharFrame menuux: the choices whole; the label only when it fits beside them
        // (Touchpad's "Tap for Input" and "Click for Input" say what they are).
        const float want = kit.SegmentedWidth(opts);
        const float all = bar_x1 - 16.0f - c.x0;
        if (kit.TextWidth(Type::Body, label) + 12.0f + want > all) {
            label.clear();
        }
        const float lw = label.empty() ? -12.0f : kit.TextWidth(Type::Body, label);
        const float room = all - lw - 12.0f;
        const float tw = kit.SegmentedWidth(opts, room);
        const Rect ts{c.x0 + lw + 12.0f, c.y0, c.x0 + lw + 12.0f + tw, c.y0 + bar_h};
        const Lock lock = model.locked[static_cast<std::size_t>(bar_id)];
        const bool enabled = lock == Lock::None;
        kit.TextMid(c.x0, ts.Cy(), Type::Body, Tok::kOnSurface, label, 0,
                    enabled ? 1.0f : kDisabledContent);
        const int th = view.hover.id == bar_id ? view.hover.index : -1;
        const int tp = view.pressed.id == bar_id ? view.pressed.index : -1;
        kit.Segmented(ts, opts, mouse ? dev.mouse_mode : model.touchpad_touch, th, tp, !enabled);
        if (enabled) {
            const auto e = kit.SegmentEdges(ts, opts);
            for (int i = 0; i < static_cast<int>(opts.size()); i++) {
                AddHit({e[static_cast<std::size_t>(i)], ts.y0, e[static_cast<std::size_t>(i + 1)], ts.y1},
                       {bar_id, i}, pane);
            }
        }
    }

    // ---- Middle: the 3DS, the chips round it ----
    const Rect slot{c.x0, c.y1 - kControlH, c.x1, c.y1};
    // AzaharFrame padsui: the mouse (no sticks, six chips a column) has a settings row over the
    // device row: Open Menu, Recentre at Edge, Cursor Speed. Its drawing is a little smaller.
    const bool mouse_page = dev.kind == DeviceKind::Mouse;
    const Rect settings{c.x0, slot.y0 - kChipGap - kChipH, c.x1, slot.y0 - kChipGap};
    const Rect area{c.x0, c.y0 + bar_h + 8.0f, c.x1, (mouse_page ? settings.y0 : slot.y0) - 8.0f};
    const Rect art{c.x0, area.y0, c.x1, area.y1 - kChipH - kChipGap};
    // The columns keep room for the widest chip; the drawing takes what is left.
    const float col_w = kChipPadL + kGlyph + kChipGap +
                        kit.TextWidthSized(kChipText, true, kWidestChip) + kChipPadR + 1.0f;
    const DrawnConsole drawn = DrawnFor(model.core.kind);
    const bool gba = drawn == DrawnConsole::Gba;
    // A host's own controller (SetEditPad) in place of the 3DS.
    const bool host_pad = model.edit_pad.Shown() && edit_pad.place && edit_pad.draw;
    const Rect room{c.x0 + col_w + kLeader, art.y0, c.x1 - col_w - kLeader, art.y1};
    const DsDrawing ds = PlaceDs(room, drawn);
    const Rect box = host_pad ? edit_pad.place(room) : ds.box;
    const int lit = listening ? view.remap.listening : -1;
    if (!host_pad) {
        DrawDs(kit, ds, lit);
    }

    const bool by_position = model.face_buttons == 0;
    struct Chip {
        int target;
        Rect r;
        DsPoint from; ///< the leader's end on the chip
    };
    std::vector<Chip> chips;
    const auto text_of = [&](int t) {
        if (host_pad) {
            const auto i = static_cast<std::size_t>(t);
            return t >= 0 && i < model.edit_pad.text.size() ? model.edit_pad.text[i] : std::string();
        }
        // AzaharFrame padsui: the mouse's Touch Screen, Open Menu (keys: the keyboard's Open
        // Menu and Modifier).
        if (Remap::HasTarget(SourceOf(dev.kind), t)) {
            const int8_t input = t == DsButton::Modifier
                                     ? dev.keys[kModifierSlot]
                                     : dev.extras[static_cast<std::size_t>(t - DsButton::Touch)];
            const std::string name = SourceName(dev.names, input);
            // Chips of their own, out of the columns: they say what they are.
            return std::string(t == DsButton::OpenMenu  ? "Open Menu: "
                               : t == DsButton::Touch   ? "Touch Screen: "
                                                        : "Modifier: ") +
                   (name.empty() ? std::string("None") : name);
        }
        if (IsStick(t)) {
            return StickSourceName(dev, t == kDsCirclePad ? 0 : 1);
        }
        const std::string name =
            SourceName(dev.names, dev.mapping[static_cast<std::size_t>(t)], by_position);
        if (t == DsButton::MicBlow) { // not in the columns either
            return "Microphone Blow: " + (name.empty() ? std::string("None") : name);
        }
        if (t == DsButton::QuickMenu) {
            return std::string(Common::AltCore::kQuickMenuLabel) + ": " +
                   (name.empty() ? std::string("None") : name);
        }
        if (t == DsButton::TurnPage) {
            return "Turn Secondary Screen Page: " + (name.empty() ? std::string("None") : name);
        }
        if (gba && (t == DsButton::X || t == DsButton::Y)) {
            return std::string(t == DsButton::X ? Common::AltCore::kAutoFireALabel
                                                : Common::AltCore::kAutoFireBLabel) +
                   ": " + (name.empty() ? std::string("None") : name);
        }
        return name;
    };
    const auto chip_w = [&](int t, float max_w) {
        std::string text = text_of(t);
        if (text.empty()) {
            text = "None";
        }
        const float w = kChipPadL + kGlyph + kChipGap + kit.TextWidthSized(kChipText, true, text) + kChipPadR;
        return std::min(w, max_w);
    };
    if (buttons) {
        const auto column = [&](const auto& list, bool left) {
            const float x_in = left ? box.x0 - kLeader : box.x1 + kLeader;
            const float max_w = left ? x_in - c.x0 : c.x1 - x_in;
            const int n = static_cast<int>(list.size());
            const float pitch = n > 1 ? (art.H() - kChipH) / static_cast<float>(n - 1) : 0.0f;
            for (int i = 0; i < n; i++) {
                const int t = list[static_cast<std::size_t>(i)];
                const float w = chip_w(t, max_w);
                const float y = art.y0 + pitch * static_cast<float>(i);
                const Rect r = left ? Rect{x_in - w, y, x_in, y + kChipH} : Rect{x_in, y, x_in + w, y + kChipH};
                chips.push_back({t, r, {left ? r.x1 : r.x0, r.Cy()}});
            }
        };
        const bool sticks = HasSticks(dev);
        if (host_pad) {
            column(model.edit_pad.left, true);
            column(model.edit_pad.right, false);
        } else if (gba && model.core.kind == Common::AltCore::CoreKind::GBA) {
            column(kGbaLeftChips, true);
            column(kGbaRightChips, false);
        } else if (gba) {
            column(kGbLeftChips, true);
            column(kGbRightChips, false);
        } else if (sticks) {
            column(kLeftChips, true);
            column(kRightChips, false);
        } else {
            column(kMouseLeftChips, true);
            column(kMouseRightChips, false);
        }
        // AzaharFrame padsui: a filter chip (Recentre at Edge) at `x` in the row `row`.
        const auto filter_chip = [&](float x, const Rect& row, Id id, bool on) {
            const std::string& label = LabelFor(id);
            constexpr float kCheckW = 18.0f + 8.0f;
            const float w = (on ? 8.0f + kCheckW : 16.0f) + kit.TextWidth(Type::Label, label) + 16.0f;
            const Rect r{x, row.y0, x + w, row.y1};
            const Target tg{id};
            if (on) {
                kit.Fill(r, kChipRadius, Tok::kSecondaryContainer);
            } else {
                kit.Fill(r, kChipRadius, Tok::kSurface);
                kit.Stroke(r, kChipRadius, 1.0f, Tok::kOutline);
            }
            const uint32_t fg = on ? Tok::kOnSecondaryContainer : Tok::kOnSurfaceVariant;
            kit.StateLayer(r, kChipRadius, fg, StateOf(view, tg));
            float tx = r.x0 + 16.0f;
            if (on) {
                kit.Icon(r.x0 + 8.0f + 9.0f, r.Cy(), 18.0f, Sym::kCheck, false, fg);
                tx = r.x0 + 8.0f + kCheckW;
            }
            kit.TextMid(tx, r.Cy(), Type::Label, fg, label);
            AddHit({r.x0, r.y0 - kChipGap * 0.5f, r.x1, r.y1 + kChipGap * 0.5f}, tg, pane);
            return r.x1 + kChipGap;
        };
        const Rect under{c.x0, area.y1 - kChipH, c.x1, area.y1}; // the row under the drawing
        float row_x = c.x0;
        if (mouse_page) {
            // The settings row: Open Menu (a chip like the others, editable), Recentre at Edge
            // (Bottom Screen mode), Cursor Speed at the end.
            const float w = chip_w(DsButton::OpenMenu, c.W());
            const Rect om{settings.x0, settings.y0, settings.x0 + w, settings.y1};
            chips.push_back({DsButton::OpenMenu, om, {om.Cx(), om.y0}});
            const std::string& label = LabelFor(Id::CursorSpeed);
            const float lw = kit.TextWidth(Type::Body, label);
            float sx = om.x1 + 16.0f;
            if (HasRecentre(dev)) {
                sx = filter_chip(sx, settings, Id::RecentreAtEdge, dev.recentre) + 8.0f;
            }
            const float slider_x0 = std::max(sx + lw + 16.0f, settings.x1 - 180.0f);
            kit.TextMid(slider_x0 - 12.0f, settings.Cy(), Type::Body, Tok::kOnSurface, label, 2);
            const Rect sl{slider_x0, settings.Cy() - 24.0f, settings.x1, settings.Cy() + 24.0f};
            const SliderRange range = SliderFor(Id::CursorSpeed);
            float t = static_cast<float>(dev.speed) / range.max;
            if (view.dragging == Id::CursorSpeed) {
                t = std::round(view.drag_t * range.max) / range.max;
            }
            kit.Slider(sl, t, {},
                       view.dragging == Id::CursorSpeed ? State::Pressed
                                                        : StateOf(view, {Id::CursorSpeed}),
                       static_cast<int>(range.max), 0.0f);
            layout.sliders.push_back({Id::CursorSpeed, sl.x0, sl.x1});
            AddHit({sl.x0 - 8.0f, settings.y0 - kChipGap * 0.5f, sl.x1, settings.y1 + kChipGap * 0.5f},
                   {Id::CursorSpeed}, pane);
            // Touch Screen leads up into the bottom screen from the row under the drawing.
            const float tw = chip_w(DsButton::Touch, c.W());
            const Rect ts{under.x0, under.y0, under.x0 + tw, under.y1};
            chips.push_back({DsButton::Touch, ts, {ts.x1, ts.Cy()}});
            row_x = ts.x1 + kChipGap;
        } else if (keyboard_page) {
            // AzaharFrame keys: in the bar, where the mouse has Mouse Mode: Open Menu, then
            // Modifier (chips like the others, editable, no leaders: neither is one button
            // of the 3DS). The drawing and its columns stay the gamepad's.
            const float room = bar_x1 - 16.0f - c.x0;
            float ow = chip_w(DsButton::OpenMenu, c.W());
            float mw = chip_w(DsButton::Modifier, c.W());
            ow = std::min(ow, room);
            mw = std::max(0.0f, std::min(mw, room - ow - kChipGap));
            const float y0 = c.y0 + (bar_h - kChipH) * 0.5f;
            const Rect om{c.x0, y0, c.x0 + ow, y0 + kChipH};
            chips.push_back({DsButton::OpenMenu, om, {om.Cx(), om.y1}});
            const Rect mod{om.x1 + kChipGap, y0, om.x1 + kChipGap + mw, y0 + kChipH};
            chips.push_back({DsButton::Modifier, mod, {mod.Cx(), mod.y1}});
        } else if (HasRecentre(dev)) {
            row_x = filter_chip(row_x, under, Id::RecentreAtEdge, dev.recentre);
        }
        // The row under the drawing: Select's and Start's chips either side of their buttons'
        // line (Select's leader then stays left of Start's), Home's under Home or, when that
        // would meet Select's, just left of it; all three moved right when the chips before them
        // need the room.
        if (host_pad) {
            // A host's row: each chip under its control, in order, kept apart and on the pane.
            std::vector<Chip> row;
            float x = row_x;
            for (const int t : model.edit_pad.under) {
                const float w = chip_w(t, c.W());
                const float at = edit_pad.anchor ? edit_pad.anchor(box, t).first : box.Cx();
                const float x0 = std::max(x, at - w * 0.5f);
                row.push_back({t, {x0, under.y0, x0 + w, under.y1}, {}});
                x = x0 + w + kChipGap;
            }
            const float over = row.empty() ? 0.0f : std::max(0.0f, row.back().r.x1 - c.x1);
            for (Chip& ch : row) {
                ch.r.x0 -= over;
                ch.r.x1 -= over;
                ch.from = {ch.r.Cx(), ch.r.y0};
                chips.push_back(ch);
            }
        } else {
            const float sel_w = chip_w(DsButton::Select, c.W());
            const float start_w = chip_w(DsButton::Start, c.W());
            const float home_w = gba ? 0.0f : chip_w(DsButton::Home, c.W());
            // AzaharVR: the running DS game's Microphone Blow, PokeDaisy's quick menu or a GBA
            // game's Turn Secondary Screen Page: first in the row, in what the three leave.
            const int t = RowApplies(Id::DsMicBlow, model.core) ? int{DsButton::MicBlow}
                          : model.core.has_quick_menu           ? int{DsButton::QuickMenu}
                          : model.core.has_pages                ? int{DsButton::TurnPage}
                                                                : -1;
            if (t >= 0) {
                const float room = c.x1 - row_x - home_w - sel_w - start_w - 3.0f * kChipGap;
                const Rect r{row_x, under.y0, row_x + chip_w(t, room), under.y1};
                chips.push_back({t, r, {r.Cx(), r.y0}});
                row_x = r.x1 + kChipGap;
            }
            float mid = ds.Anchor(DsButton::Start).x;
            mid = std::min(mid, c.x1 - start_w - kChipGap * 0.5f);
            Rect start{mid + kChipGap * 0.5f, under.y0, mid + kChipGap * 0.5f + start_w, under.y1};
            Rect sel{start.x0 - kChipGap - sel_w, start.y0, start.x0 - kChipGap, start.y1};
            float hx = gba ? sel.x0
                           : std::min(ds.Anchor(DsButton::Home).x - home_w * 0.5f,
                                      sel.x0 - kChipGap - home_w);
            if (hx < row_x) {
                const float dx = std::min(row_x - hx, c.x1 - start.x1);
                hx += dx;
                start.x0 += dx;
                start.x1 += dx;
                sel.x0 += dx;
                sel.x1 += dx;
            }
            const Rect home{hx, start.y0, hx + home_w, start.y1};
            if (!gba) {
                chips.push_back({DsButton::Home, home, {home.Cx(), home.y0}});
            }
            chips.push_back({DsButton::Select, sel, {sel.Cx(), sel.y0}});
            chips.push_back({DsButton::Start, start, {start.Cx(), start.y0}});
        }
        if (host_pad) { // the host draws its controller, the leaders and their dots
            std::vector<EditPadEnd> ends;
            for (const Chip& ch : chips) {
                ends.push_back({ch.target, ch.from.x, ch.from.y});
            }
            edit_pad.draw(kit, box, lit, ends);
        }
        // The mouse's Touch Screen leads into the bottom screen near its bottom left corner;
        // Open Menu has no leader.
        const Rect bs = ds.BottomScreen();
        const DsPoint touch_at{bs.x0 + 6.0f, bs.y0 + bs.H() * 0.8f};
        const auto off_the_drawing = [gba, host_pad](int t) {
            return host_pad || (gba && t == DsButton::Touch) || t == DsButton::OpenMenu || t == DsButton::Modifier || t == DsButton::MicBlow ||
                   t == DsButton::QuickMenu || t == DsButton::TurnPage;
        };
        for (const Chip& ch : chips) {
            if (off_the_drawing(ch.target)) {
                continue;
            }
            const DsPoint to = ch.target == DsButton::Touch ? touch_at : ds.Anchor(ch.target);
            kit.Line(ch.from.x, ch.from.y, to.x, to.y, 1.5f, Tok::kOutline);
        }
        for (const Chip& ch : chips) {
            if (ch.target == DsButton::Touch && !gba && !host_pad) {
                const bool on = ch.target == lit;
                if (on) {
                    kit.Dot(touch_at.x, touch_at.y, 7.0f, Tok::kPrimary, 0.3f);
                }
                kit.Dot(touch_at.x, touch_at.y, on ? 4.5f : 3.5f, Tok::kPrimary);
            } else if (!off_the_drawing(ch.target)) {
                DrawDsDot(kit, ds, ch.target, ch.target == lit);
            }
        }
    }
    for (const Chip& ch : chips) {
        const int t = ch.target;
        const Rect& r = ch.r;
        const bool on = t == lit;
        const Target tg{Id::RemapChip, t};
        std::string text = text_of(t);
        const bool none = text.empty();
        if (none) {
            text = "None";
        }
        uint32_t ink = none ? Tok::kOnSurfaceVariant : Tok::kOnSurface;
        uint32_t glyph_fg = Tok::kPrimary, glyph_bg = Tok::kSecondaryContainer;
        kit.Fill(r, kChipRadius, Tok::kSurface);
        if (on) {
            kit.Fill(r, kChipRadius, Tok::kPrimaryContainer);
            kit.Stroke(r, kChipRadius, 2.0f, Tok::kPrimary);
            ink = Tok::kOnPrimaryContainer;
            glyph_fg = Tok::kOnPrimary;
            glyph_bg = Tok::kPrimary;
        } else {
            kit.Stroke(r, kChipRadius, 1.0f, Tok::kOutline);
        }
        kit.StateLayer(r, kChipRadius, on ? Tok::kOnPrimaryContainer : Tok::kOnSurfaceVariant,
                       StateOf(view, tg));
        const Rect gb{r.x0 + kChipPadL, r.Cy() - kGlyph * 0.5f, r.x0 + kChipPadL + kGlyph,
                      r.Cy() + kGlyph * 0.5f};
        if (host_pad && edit_pad.glyph) {
            edit_pad.glyph(kit, gb, t, glyph_fg, glyph_bg);
        } else {
            DrawDsGlyph(kit, gb, t, glyph_fg, glyph_bg, drawn);
        }
        const float tx = gb.x1 + kChipGap;
        kit.TextSized(tx, r.Cy() + kit.CapHeightSized(kChipText, true) * 0.5f, kChipText, true, ink,
                      kit.Fit(Type::Label, text, r.x1 - kChipPadR - tx + 1.0f));
        // The target: the chip and half the gap over and under it (48 dp, Material's minimum).
        AddHit({r.x0, r.y0 - kChipGap * 0.5f, r.x1, r.y1 + kChipGap * 0.5f}, tg, pane);
    }

    // The Pointer Test: where the touchpad or the mouse touches the bottom screen now.
    const PointerTest& pt = model.devices.pointer;
    if (HasPointer(dev) && pt.shown && !gba && !host_pad) {
        const Rect bs = ds.BottomScreen();
        const float x = bs.x0 + std::clamp(pt.x, 0.0f, 1.0f) * bs.W();
        const float y = bs.y0 + std::clamp(pt.y, 0.0f, 1.0f) * bs.H();
        const float op = 1.0f; // AzaharFrame menuux: the Touchpad row has no Off now
        constexpr float kRing = 10.0f;
        kit.Clip(bs);
        if (pt.down) {
            kit.Dot(x, y, kRing, Tok::kPrimary, 0.3f * op);
            kit.Dot(x, y, 4.5f, Tok::kPrimary, op);
        }
        kit.Stroke({x - kRing, y - kRing, x + kRing, y + kRing}, kRing, 2.0f, Tok::kPrimary, op);
        kit.ClearClip();
    }

    // ---- Bottom: the devices and Reset to Default, or the snackbar ----
    if (listening) {
        // Material snackbar: inverse surface, 4 dp corners, the message, the action in inverse
        // primary (a text button) at its end.
        std::string prompt = !IsStick(view.remap.listening) ? "Press a Button\xE2\x80\xA6"
                             : view.remap.step == 0       ? "Push the Stick Up\xE2\x80\xA6"
                                                          : "Push the Stick Right\xE2\x80\xA6";
        if (keyboard_page) {
            // AzaharFrame keys: a key, or a stick's four keys in turn.
            static constexpr std::array<const char*, 4> kKeyFor{
                "Press a Key for Up\xE2\x80\xA6", "Press a Key for Down\xE2\x80\xA6",
                "Press a Key for Left\xE2\x80\xA6", "Press a Key for Right\xE2\x80\xA6"};
            prompt = !IsStick(view.remap.listening)
                         ? "Press a Key\xE2\x80\xA6"
                         : kKeyFor[static_cast<std::size_t>(std::clamp(view.remap.step, 0, 3))];
        }
        if (view.remap.countdown > 0) {
            // AzaharFrame input2: 3, 2, 1, then it closes and the binding stays as it was.
            prompt += " " + std::to_string(view.remap.countdown);
        }
        const std::string& action = LabelFor(Id::RemapCancel);
        const float text = 16.0f;
        const float tw = kit.TextWidthSized(text, false, prompt);
        const float aw = kit.TextWidth(Type::Label, action) + 24.0f;
        const float w = std::max(344.0f, 16.0f + tw + 24.0f + aw + 8.0f);
        const Rect bar{c.Cx() - w * 0.5f, slot.y0, c.Cx() + w * 0.5f, slot.y1};
        kit.Fill(bar, 4.0f, Tok::kInverseSurface);
        kit.TextSized(bar.x0 + 16.0f, bar.Cy() + kit.CapHeightSized(text, false) * 0.5f, text, false,
                      Tok::kInverseOnSurface, prompt);
        const Rect cancel{bar.x1 - 8.0f - aw, bar.y0 + 4.0f, bar.x1 - 8.0f, bar.y1 - 4.0f};
        kit.StateLayer(cancel, cancel.H() * 0.5f, Tok::kInversePrimary, StateOf(view, {Id::RemapCancel}));
        kit.TextMid(cancel.Cx(), cancel.Cy(), Type::Label, Tok::kInversePrimary, action, 1);
        AddHit({cancel.x0, bar.y0, cancel.x1, bar.y1}, {Id::RemapCancel}, pane);
        return;
    }
    // AzaharFrame padsui: Use This Device at the end of the row, for every device but the Frame
    // Controllers (always used).
    float right = slot.x1;
    // Share Buttons (global, every device with buttons): a switch at the end of the row, then
    // Use This Device before it. Its tooltip is ExplainFor.
    if (sel && buttons) {
        const std::string& label = LabelFor(Id::ShareButtons);
        const float w = kit.TextWidth(Type::Label, label) + 12.0f + 52.0f;
        const Rect sw{right - w, slot.y0, right, slot.y1};
        const State st = StateOf(view, {Id::ShareButtons});
        kit.StateLayer({sw.x0 - 12.0f, sw.y0, sw.x1 + 8.0f, sw.y1}, 16.0f, Tok::kOnSurface, st);
        kit.TextMid(sw.x0, sw.Cy(), Type::Label, Tok::kOnSurface, label);
        kit.Switch(sw, model.share_buttons, st);
        AddHit({sw.x0 - 12.0f, sw.y0, sw.x1, sw.y1}, {Id::ShareButtons}, pane);
        anchors.push_back({Id::ShareButtons, sw.x0, sw.y0 - 4.0f, Lock::None});
        right = sw.x0 - 12.0f - 16.0f;
    }
    if (sel && dev.kind != DeviceKind::Frame) {
        const std::string& label = LabelFor(Id::UseDevice);
        const float w = kit.TextWidth(Type::Label, label) + 12.0f + 52.0f;
        const Rect sw{right - w, slot.y0, right, slot.y1};
        const State st = StateOf(view, {Id::UseDevice});
        kit.StateLayer({sw.x0 - 12.0f, sw.y0, sw.x1 + 8.0f, sw.y1}, 16.0f, Tok::kOnSurface, st);
        kit.TextMid(sw.x0, sw.Cy(), Type::Label, Tok::kOnSurface, label);
        kit.Switch(sw, dev.enabled, st);
        AddHit({sw.x0 - 12.0f, sw.y0, sw.x1, sw.y1}, {Id::UseDevice}, pane);
        right = sw.x0 - 12.0f - 16.0f;
    }
    // Material filter chips: 8 dp corners, an outline, the chosen one in the secondary container
    // with a check. Each has a dot when its device is connected (hollow while it is not used).
    // Too many for the row: each gets an equal share and its name is shortened.
    const int n = static_cast<int>(model.devices.list.size());
    constexpr float kCheckW = 18.0f + 8.0f;
    constexpr float kDotW = 8.0f + 8.0f; ///< the status dot and its gap
    std::vector<float> widths;
    float total = 0.0f;
    for (int i = 0; i < n; i++) {
        const EditDevice& d = model.devices.list[static_cast<std::size_t>(i)];
        const bool chosen = i == model.devices.selected;
        const float w = (chosen ? 8.0f + kCheckW : 16.0f) + (d.connected ? kDotW : 0.0f) +
                        kit.TextWidth(Type::Label, d.name) + 16.0f;
        widths.push_back(w);
        total += w + (i > 0 ? kChipGap : 0.0f);
    }
    const float avail = right - slot.x0;
    const float share = n > 0 ? (avail - kChipGap * static_cast<float>(n - 1)) / static_cast<float>(n) : 0.0f;
    float x = slot.x0;
    for (int i = 0; i < n; i++) {
        const EditDevice& d = model.devices.list[static_cast<std::size_t>(i)];
        const bool chosen = i == model.devices.selected;
        const float w = total > avail ? std::min(widths[static_cast<std::size_t>(i)], share)
                                      : widths[static_cast<std::size_t>(i)];
        const Rect r{x, slot.Cy() - kChipH * 0.5f, x + w, slot.Cy() + kChipH * 0.5f};
        const Target tg{Id::EditDevice, i};
        if (chosen) {
            kit.Fill(r, kChipRadius, Tok::kSecondaryContainer);
        } else {
            kit.Stroke(r, kChipRadius, 1.0f, Tok::kOutline);
        }
        const uint32_t fg = chosen ? Tok::kOnSecondaryContainer : Tok::kOnSurfaceVariant;
        kit.StateLayer(r, kChipRadius, fg, StateOf(view, tg));
        float tx = r.x0 + 16.0f;
        if (chosen) {
            kit.Icon(r.x0 + 8.0f + 9.0f, r.Cy(), 18.0f, Sym::kCheck, false, fg);
            tx = r.x0 + 8.0f + kCheckW;
        }
        if (d.connected) {
            const float dx = tx + 4.0f;
            if (d.enabled) {
                kit.Dot(dx, r.Cy(), 4.0f, Tok::kPrimary);
            } else {
                kit.Stroke({dx - 4.0f, r.Cy() - 4.0f, dx + 4.0f, r.Cy() + 4.0f}, 4.0f, 1.5f, fg);
            }
            tx += kDotW;
        }
        kit.TextMid(tx, r.Cy(), Type::Label, fg,
                    kit.Fit(Type::Label, d.name, r.x1 - 16.0f - tx + 1.0f));
        AddHit({r.x0, slot.y0, r.x1, slot.y1}, tg, pane);
        x += w + kChipGap;
    }
}

// AzaharFrame reticle: the scope control's measures (dp).
namespace {
constexpr float kScopeMoreW = 32.0f;    ///< the ⋮ button
constexpr float kScopeGapMore = 2.0f;   ///< between the toggle and ⋮
constexpr float kScopeGapX = 6.0f;      ///< between the tab's own controls and the toggle
constexpr float kScopeRowsGap = 16.0f;  ///< under the toggle's line, before the rows
/// Controls: Edit Controls' top under the toggle, clear of Per-Game's count tooltip (34 dp).
constexpr float kScopeEditGap = 40.0f;

/// The room a row's label takes.
// An "Experimental" chip right after a row's label, where no Experimental subheader is over it
// (Angel's Aim's page), in the style of its Alpha chip.
constexpr float kRowChipH = 32.0f, kRowChipPad = 12.0f, kRowChipGap = 12.0f;
const char* RowChip(Id id, Tab tab = Tab::Settings) {
    if (id == Id::Kiu60Fps || (id == Id::FoveatedRendering && tab == Tab::Mods)) {
        return Immersive::Names::kExperimental;
    }
    return nullptr;
}
float RowChipWidth(const Kit& kit, Id id, Tab tab = Tab::Settings) {
    const char* chip = RowChip(id, tab);
    return chip ? kRowChipGap + kit.TextWidth(Type::Label, chip) + kRowChipPad * 2.0f : 0.0f;
}

float LabelRoom(const Kit& kit, const MenuModel& model, Id id, Tab tab = Tab::Settings) {
    (void)model;
    return kit.TextWidth(Type::Body, LabelFor(id)) + RowChipWidth(kit, id, tab);
}
} // namespace

void TabMenu::DrawControls(Kit& kit, const MenuModel& model, const MenuView& view,
                           const Rect& pane) {
    if (view.remap.editing) {
        DrawEditControls(kit, model, view, pane);
        return;
    }
    const Rect c{pane.x0 + kPad, pane.y0 + kPad, pane.x1 - kPad, pane.y1 - kPad};
    // AzaharFrame reticle: the scope control at the top right, as on Settings and Position.
    const float scope_x0 = DrawScope(kit, model, view, c, pane);
    // AzaharVR: three sections (Buttons, Pointing, Motion) on the left, those the running game's
    // console has; with Buttons alone, its pages (In Game, Azahar's Window) are there instead.
    std::vector<std::string> sections;
    std::vector<int> section_values;
    for (int i = 0; i < static_cast<int>(ControlsSection::Count); i++) {
        if (ControlsSectionShown(static_cast<ControlsSection>(i), model.core)) {
            sections.push_back(OptionsFor(Id::ControlsSection)[static_cast<std::size_t>(i)]);
            section_values.push_back(i);
        }
    }
    const bool one_section = sections.size() < 2;
    const ControlsSection section = ControlsSectionShown(view.controls_section, model.core)
                                        ? view.controls_section
                                        : ControlsSection::Buttons;
    const bool buttons = section == ControlsSection::Buttons;
    if (!one_section) {
        const auto place = [&section_values](int value) {
            const auto it = std::find(section_values.begin(), section_values.end(), value);
            return it == section_values.end() ? -1
                                              : static_cast<int>(it - section_values.begin());
        };
        const Rect ss{c.x0, c.y0, c.x0 + kit.SegmentedWidth(sections, scope_x0 - kScopeGapX - c.x0),
                      c.y0 + kControlH};
        const int sh = view.hover.id == Id::ControlsSection ? view.hover.index : -1;
        const int sp = view.pressed.id == Id::ControlsSection ? view.pressed.index : -1;
        kit.Segmented(ss, sections, place(static_cast<int>(section)), place(sh), place(sp));
        const auto se = kit.SegmentEdges(ss, sections);
        for (std::size_t i = 0; i < sections.size(); i++) {
            AddHit({se[i], ss.y0, se[i + 1], ss.y1}, {Id::ControlsSection, section_values[i]},
                   pane);
        }
    }
    // AzaharFrame kiufix: under the sections, the page scrolls (as the Settings tab's list).
    const Rect list{pane.x0, c.y0 + kControlH + kScopeRowsGap, pane.x1, pane.y1 - 8.0f};
    constexpr float kChoiceH = kControlH + 8.0f;
    constexpr float kSupportH = 16.0f; ///< the Touchpad's supporting line and its gaps
    const bool show_touch_rows = section == ControlsSection::Pointing;
    const bool show_motion_rows =
        section == ControlsSection::Motion && RowApplies(Id::MotionControls, model.core);
    const bool show_aim_rows =
        section == ControlsSection::Motion && RowApplies(Id::GyroAim, model.core);
    const bool reticle_on = show_touch_rows && model.bottom_screen_reticle != 0;
    const float rows_h =
        show_touch_rows
            ? (kChoiceH + kSupportH + kChoiceH + (reticle_on ? 3.0f * kChoiceH : 0.0f))
            : 0.0f;
    // Buttons: the pages and Edit Controls in a row of their own (the pages over the list while
    // it is the only section), the picture under it as wide as the pane, then the rows; one shows
    // under the picture without scrolling.
    const float pages_h = buttons && !one_section ? kChoiceH : 0.0f;
    // AzaharVR pchelp: no drawings of these controllers: the help's rows as text, as tall as
    // they need.
    const int text_rows =
        model.controls_text_rows[static_cast<std::size_t>(std::clamp(model.controls_page, 0, 1))];
    const bool picture_page = model.controls_page == 0 && model.controls_picture_aspect > 0.0f;
    const float picture_h =
        !buttons       ? 0.0f
        : picture_page // as wide as the pane, one row still showing under it
            ? std::min((pane.x1 - pane.x0 - 16.0f) * model.controls_picture_aspect,
                       list.y1 - list.y0 - pages_h - 4.0f - kChoiceH - 8.0f)
        : text_rows > 0 ? ControlsTextHeight(text_rows)
                        : 320.0f;
    const float button_rows_h =
        buttons ? kChoiceH * ((model.show_controllers ? 3.0f : 2.0f) +
                              (model.controller_type_row ? 1.0f : 0.0f))
                : 0.0f;
    // Aiming's rows: Aiming and Gyro Sensitivity always; Recoil (with its own rows) while it is on;
    // Laser Sight, Keep Reticle on Screen and Grip Frees Aim (AzaharFrame kiuaim3) with Direct Aim
    // (stored 2). Kid Icarus: Uprising's own are on the Angel's Aim page (AzaharFrame kiuaim).
    const std::vector<Id> aim_rows =
        show_aim_rows ? ControlsAimingRows(model) : std::vector<Id>{};
    const float motion_h = show_motion_rows ? kChoiceH : 0.0f;
    const float aim_block_h = kChoiceH * static_cast<float>(aim_rows.size());
    const float content_h =
        pages_h + picture_h + 4.0f + button_rows_h + rows_h + motion_h + aim_block_h + 8.0f;
    const float max_scroll = std::max(0.0f, std::ceil(content_h - list.H()));
    layout.max_scroll = max_scroll;
    layout.scroll_step = kChoiceH;
    const float scroll =
        std::clamp(view.scroll[static_cast<std::size_t>(view.tab)], 0.0f, max_scroll);
    // Where Aiming is: the scroll that brings it to the top.
    layout.aiming_scroll = std::min(max_scroll, 4.0f + motion_h);
    layout.controls = show_aim_rows;
    const float top = list.y0 - scroll;
    kit.Clip(list);
    // AzaharFrame menu: the pages on the left. AzaharFrame reticle: Edit Controls clear of
    // Per-Game's count tooltip (34 dp under the toggle): beside the pages, or, while they are over
    // the list, at the right under it, beside the picture.
    const float edit_w =
        std::min(200.0f, kit.TextWidth(Type::Label, LabelFor(Id::EditControls)) + 82.0f);
    Rect edit{c.x1 - edit_w, top + kScopeEditGap - kScopeRowsGap, c.x1, 0.0f};
    if (buttons) {
        const auto& pages = OptionsFor(Id::ControlsPage);
        // Beside each other, the pages as wide as their labels.
        const float room = one_section ? scope_x0 - kScopeGapX - c.x0 : 300.0f;
        const float seg_y = one_section ? c.y0 : top;
        const Rect seg{c.x0, seg_y, c.x0 + kit.SegmentedWidth(pages, room), seg_y + kControlH};
        if (!one_section) {
            edit = {seg.x1 + 12.0f, top, seg.x1 + 12.0f + edit_w, 0.0f};
        }
        edit.y1 = edit.y0 + kControlH;
        const int hover = view.hover.id == Id::ControlsPage ? view.hover.index : -1;
        const int pressed = view.pressed.id == Id::ControlsPage ? view.pressed.index : -1;
        if (!HostLeavesOut(Id::ControlsPage, model.core)) {
            kit.Clip(one_section ? pane : list);
            kit.Segmented(seg, pages, model.controls_page, hover, pressed);
            kit.Clip(list);
            const auto pe = kit.SegmentEdges(seg, pages);
            for (int i = 0; i < static_cast<int>(pages.size()); i++) {
                AddHit({pe[static_cast<std::size_t>(i)], seg.y0,
                        pe[static_cast<std::size_t>(i + 1)], seg.y1},
                       {Id::ControlsPage, i}, one_section ? pane : list);
            }
        }
        if (!HostLeavesOut(Id::EditControls, model.core)) {
            kit.Button(edit, ButtonStyle::Tonal, Sym::kEdit, LabelFor(Id::EditControls),
                       StateOf(view, {Id::EditControls}));
            AddHit(edit, {Id::EditControls}, list);
        }
    }
    const auto visible = [&list](const Rect& r) { return r.y1 > list.y0 && r.y0 < list.y1; };
    // Touchpad: a label and its two choices; AzaharFrame menuux: under them one line saying what
    // the chosen one does (the only row with a supporting line: the owner asked for it).
    // AzaharFrame mouse: Bottom Screen Reticle under that line, the same way.
    // AzaharFrame reticle: in Global, a row the game has its own value for is greyed (its
    // tooltip says why), as on the Settings tab.
    // AzaharFrame kiu: `right`, the row's right end when it shares its row (At Edge).
    const auto choice_row = [&](Id id, float y0, int value, float right = 0.0f) {
        const bool shared = right > 0.0f;
        if (!shared) {
            right = c.x1;
        }
        if (HostLeavesOut(id, model.core)) { // no height: the next row takes its place
            return Rect{c.x0 - 12.0f, y0, right + 12.0f, y0};
        }
        const Rect row{c.x0 - 12.0f, y0, right + 12.0f, y0 + kControlH + 8.0f};
        const Lock lock = model.locked[static_cast<std::size_t>(id)];
        const bool enabled = lock == Lock::None;
        AddHit(row, {id, kLabelIndex}, list);
        if (visible(row)) {
            anchors.push_back({id, c.x0, row.y0 + 6.0f, lock});
        }
        kit.TextMid(c.x0, row.Cy(), Type::Body, Tok::kOnSurface, LabelFor(id), 0,
                    enabled ? 1.0f : kDisabledContent);
        const std::vector<std::string> own_opts =
            id == Id::BottomScreenReticle ? BottomScreenReticleOptions(model.gaze_available)
                                          : std::vector<std::string>();
        const auto& opts = id == Id::BottomScreenReticle ? own_opts : OptionsFor(id);
        // AzaharFrame input2: up to 0.64 of the width (the reticle's choices need it).
        // AzaharVR: the rows moved here have what their labels leave, as in Settings.
        const bool wide = id == Id::FaceButtons || id == Id::PcFaceButtons ||
                          id == Id::ControllersInFront || id == Id::MotionControls ||
                          (id == Id::BottomScreenReticle && model.gaze_available);
        const float room = shared || wide ? right - c.x0 - kit.TextWidth(Type::Body, LabelFor(id)) - 16.0f
                                  : c.W() * 0.64f;
        const float tw = kit.SegmentedWidth(opts, room);
        const Rect ts{right - tw, row.Cy() - kControlH * 0.5f, right, row.Cy() + kControlH * 0.5f};
        const int th = view.hover.id == id ? view.hover.index : -1;
        const int tpr = view.pressed.id == id ? view.pressed.index : -1;
        kit.Segmented(ts, opts, value, th, tpr, !enabled);
        if (enabled) {
            const auto e = kit.SegmentEdges(ts, opts);
            for (int i = 0; i < static_cast<int>(opts.size()); i++) {
                AddHit({e[static_cast<std::size_t>(i)], ts.y0, e[static_cast<std::size_t>(i + 1)], ts.y1},
                       {id, i}, list);
                if (HasOptionTips(id) && visible(row)) { // AzaharFrame xfergpu: a choice's own tooltip
                    anchors.push_back({id, c.x0, row.y0 + 6.0f, lock, i,
                                       (e[static_cast<std::size_t>(i)] +
                                        e[static_cast<std::size_t>(i + 1)]) *
                                           0.5f,
                                       ExplainOption(id, i)});
                }
            }
        }
        return row;
    };
    // AzaharFrame reticle: Reticle Speed, a slider row as on the Settings tab (its value at the
    // right, "2.0x"), as wide as the reticle's choices.
    const auto slider_row = [&](Id id, float y0, int value) {
        const Rect row{c.x0 - 12.0f, y0, c.x1 + 12.0f, y0 + kControlH + 8.0f};
        const Lock lock = model.locked[static_cast<std::size_t>(id)];
        const bool enabled = lock == Lock::None;
        AddHit(row, {id, kLabelIndex}, list);
        if (visible(row)) {
            anchors.push_back({id, c.x0, row.y0 + 6.0f, lock});
        }
        kit.TextMid(c.x0, row.Cy(), Type::Body, Tok::kOnSurface, LabelFor(id), 0,
                    enabled ? 1.0f : kDisabledContent);
        const SliderRange range = SliderFor(id);
        float v = std::clamp(static_cast<float>(value), range.min, range.max);
        if (view.dragging == id) {
            v = range.min + std::round(view.drag_t * (range.max - range.min) / range.step) *
                                range.step;
        }
        const float tw = kit.SegmentedWidth(OptionsFor(Id::BottomScreenReticle), c.W() * 0.64f);
        const Rect sl{c.x1 - tw, row.y0, c.x1, row.y1};
        const int stops = range.step > 1.5f ? static_cast<int>((range.max - range.min) / range.step) : 0;
        kit.Slider(sl, (v - range.min) / (range.max - range.min), SliderText(id, v),
                   view.dragging == id ? State::Pressed : StateOf(view, {id}, enabled), stops);
        layout.sliders.push_back({id, sl.x0, sl.x1 - 80.0f});
        if (enabled) {
            AddHit(sl, {id}, list);
        }
        return row;
    };
    // AzaharFrame fixes7: Aim Only While Pressed and Right Stick Moves Touch, two switches side
    // by side in one row (each half toggles its own), so the controller picture keeps its room.
    // AzaharFrame kiugyro: C-Stick at Edge (AzaharFrame kiu) is shelved: no row (Gyro Aim
    // replaces it; AZAHARFRAME_CSTICK_EDGE=1 brings back its behaviour, not its row).
    const auto switch_half = [&](Id id, const Rect& half, bool on) {
        if (HostLeavesOut(id, model.core)) {
            return;
        }
        const Lock lock = model.locked[static_cast<std::size_t>(id)];
        const bool enabled = lock == Lock::None;
        const State st = StateOf(view, {id}, enabled);
        if (enabled) {
            kit.StateLayer(half, 16.0f, Tok::kOnSurface, st);
        }
        const float label_x = half.x0 + 12.0f;
        kit.TextMid(label_x, half.Cy(), Type::Body, Tok::kOnSurface, LabelFor(id), 0,
                    enabled ? 1.0f : kDisabledContent);
        kit.Switch({label_x, half.y0, half.x1 - 12.0f, half.y1}, on, st);
        AddHit(half, {id, enabled ? -1 : kLabelIndex}, list);
        if (visible(half)) {
            anchors.push_back({id, label_x, half.y0 + 6.0f, lock});
        }
    };
    // AzaharVR pchelp: Controllers, a menu button (its menu over everything, last).
    Rect open_anchor{};
    int open_selected = 0;
    const auto menu_row = [&](Id id, float y0, int value) {
        if (HostLeavesOut(id, model.core)) {
            return Rect{c.x0 - 12.0f, y0, c.x1 + 12.0f, y0};
        }
        const Rect row{c.x0 - 12.0f, y0, c.x1 + 12.0f, y0 + kControlH + 8.0f};
        const Lock lock = model.locked[static_cast<std::size_t>(id)];
        const bool enabled = lock == Lock::None;
        AddHit(row, {id, kLabelIndex}, list);
        if (visible(row)) {
            anchors.push_back({id, c.x0, row.y0 + 6.0f, lock});
        }
        kit.TextMid(c.x0, row.Cy(), Type::Body, Tok::kOnSurface, LabelFor(id), 0,
                    enabled ? 1.0f : kDisabledContent);
        const auto& opts = OptionsFor(id);
        const float label_x1 = c.x0 + kit.TextWidth(Type::Body, LabelFor(id)) + 16.0f;
        const Rect mb{std::max(label_x1, c.x1 - 420.0f), row.Cy() - kControlH * 0.5f, c.x1,
                      row.Cy() + kControlH * 0.5f};
        const int sel = std::clamp(value, 0, static_cast<int>(opts.size()) - 1);
        kit.MenuButton(mb, opts[static_cast<std::size_t>(sel)], view.open_menu == id,
                       StateOf(view, {id}, enabled), false);
        if (enabled) {
            AddHit(mb, {id}, list);
        }
        if (view.open_menu == id) {
            open_anchor = mb;
            open_selected = sel;
        }
        return row;
    };
    const float rows_y0 = top + pages_h + picture_h + 4.0f;
    const Rect area{pane.x0 + 8.0f, top + pages_h, one_section ? edit.x0 - 12.0f : pane.x1 - 8.0f,
                    rows_y0 - 4.0f};
    if (diagram && buttons) {
        diagram(kit, area, model.controls_page);
    }
    if (buttons) { // AzaharVR: moved from Settings, General
        float face_y = rows_y0;
        if (model.controller_type_row) { // AzaharVR pchelp: PC builds
            face_y = menu_row(Id::ControllerType, rows_y0, model.controller_type).y1;
        }
        // AzaharVR: Quest, XR Elite and Index controllers have their own, per game.
        const Rect face = model.pc_scheme
                              ? choice_row(Id::PcFaceButtons, face_y, model.pc_face_buttons)
                              : choice_row(Id::FaceButtons, face_y, model.face_buttons);
        const Rect show{face.x0, face.y1, face.x1, face.y1 + kChoiceH};
        switch_half(Id::ShowControllers, show, model.show_controllers);
        if (model.show_controllers) { // AzaharFrame ctrlfront
            choice_row(Id::ControllersInFront, show.y1, model.controllers_in_front);
        }
    }
    if (show_motion_rows) {
        choice_row(Id::MotionControls, rows_y0, model.motion_controls);
    }
    if (show_touch_rows) {
        const Rect tp_row = choice_row(Id::TouchpadTouch, rows_y0, model.touchpad_touch);
        const float support_y = tp_row.y1 + 6.0f;
        const bool tp_enabled =
            model.locked[static_cast<std::size_t>(Id::TouchpadTouch)] == Lock::None;
        kit.TextMid(c.x0, support_y, Type::Tooltip, Tok::kOnSurfaceVariant,
                    kit.Fit(Type::Tooltip, TouchpadSupporting(model.touchpad_touch), c.W()), 0,
                    tp_enabled ? 1.0f : kDisabledContent);
        const Rect reticle_row =
            choice_row(Id::BottomScreenReticle, support_y + 10.0f, model.bottom_screen_reticle);
        if (reticle_on) {
            const Rect speed_row = slider_row(Id::ReticleSpeed, reticle_row.y1, model.reticle_speed);
            const float mid = (c.x0 + c.x1) * 0.5f;
            const Rect edge_row = choice_row(Id::ReticleAtEdge, speed_row.y1, model.reticle_at_edge);
            const Rect pair{c.x0 - 12.0f, edge_row.y1, c.x1 + 12.0f, edge_row.y1 + kChoiceH};
            switch_half(Id::ReticleCenter, {pair.x0, pair.y0, mid - 12.0f, pair.y1},
                        model.reticle_center);
            switch_half(Id::ReticleStick, {mid + 12.0f, pair.y0, pair.x1, pair.y1},
                        model.reticle_stick);
        }
    }

    // ---- AzaharFrame kiufix: Aiming (moved from Settings, General) ----
    if (show_aim_rows) {
        float y = rows_y0 + motion_h;
    const auto switch_row = [&](Id id, bool on) {
        switch_half(id, {c.x0 - 12.0f, y, c.x1 + 12.0f, y + kChoiceH}, on);
    };
    for (const Id id : aim_rows) {
        switch (id) {
        case Id::GyroAim:
            choice_row(id, y, AimingIndexOf(model.gyro_aim));
            break;
        case Id::GripFreesAim: // AzaharFrame kiuaim3
            choice_row(id, y, std::clamp(model.grip_frees_aim, 0, 1));
            break;
        case Id::KeepOnScreen:
            switch_row(id, model.keep_on_screen);
            break;
        case Id::GyroSensitivity:
            slider_row(id, y, model.gyro_sensitivity);
            break;
        case Id::RecoilCharged:
            slider_row(id, y, model.recoil_charged);
            break;
        case Id::RecoilRapid:
            slider_row(id, y, model.recoil_rapid);
            break;
        case Id::Recoil:
            switch_row(id, model.recoil);
            break;
        case Id::LaserSight:
            switch_row(id, model.laser_sight);
            break;
        default:
            break;
        }
        y += kChoiceH;
    }
    }
    kit.ClearClip();
    DrawScrollbar(kit, view, list, pane.x1, content_h, max_scroll, scroll); // AzaharFrame scroll
    DrawOpenMenu(kit, model, view, pane, open_anchor, open_selected); // AzaharVR pchelp
    DrawScopeMenu(kit, model, view, pane);
}

// ---- AzaharFrame reticle: the scope control (tab_menu.h) -------------------------------------
// One place draws it for the Settings, Controls and Position tabs: the same size and spot (the
// top right of the pane's content), so a later restyle changes all three. It replaced the
// Settings tab's scope menu button and the per-row "This Game" chips (owner's design, round 24).

float TabMenu::DrawScope(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& c,
                         const Rect& pane, const Rect* clip) {
    const Rect& hits = clip ? *clip : pane; // AzaharFrame kiu132: the Angel's Aim segment's list
    static const std::vector<std::string> kGlobalOnly{"Global"};
    const auto& both = OptionsFor(Id::Scope);
    const bool per_game_ok = model.locked[static_cast<std::size_t>(Id::Scope)] == Lock::None;
    const auto& opts = per_game_ok ? both : kGlobalOnly;
    // As wide with or without a game, so nothing beside it moves.
    const float seg_w = kit.SegmentedWidth(both);
    const Rect more{c.x1 - kScopeMoreW, c.y0, c.x1, c.y0 + kControlH};
    const Rect seg{more.x0 - kScopeGapMore - seg_w, c.y0, more.x0 - kScopeGapMore,
                   c.y0 + kControlH};
    const int hover = view.hover.id == Id::Scope ? view.hover.index : -1;
    const int pressed = view.pressed.id == Id::Scope ? view.pressed.index : -1;
    kit.Segmented(seg, opts, per_game_ok ? std::clamp(model.scope, 0, 1) : 0, hover, pressed);
    if (per_game_ok) {
        const auto e = kit.SegmentEdges(seg, opts);
        for (int i = 0; i < static_cast<int>(opts.size()); i++) {
            AddHit({e[static_cast<std::size_t>(i)], seg.y0, e[static_cast<std::size_t>(i + 1)],
                    seg.y1},
                   {Id::Scope, i}, hits);
        }
    } else {
        // No game that can have its own settings: Global alone, and its tooltip says why.
        AddHit(seg, {Id::Scope, kLabelIndex}, hits);
        anchors.push_back({Id::Scope, seg.x0, seg.y0 + 6.0f,
                           model.locked[static_cast<std::size_t>(Id::Scope)], -1, seg.Cx()});
    }
    // ⋮: Use Global Values for All, while this tab (the Settings tab: this section) has any.
    const std::vector<Id> rows =
        GameValueRows(model, view.tab, view.section, view.mods_segment, view.page);
    const bool can_clear = per_game_ok && !rows.empty();
    const Target more_t{Id::ScopeMore};
    const State ms = view.open_menu == Id::ScopeMore ? State::Pressed
                                                     : StateOf(view, more_t, can_clear);
    kit.StateLayer({more.Cx() - 16.0f, more.Cy() - 20.0f, more.Cx() + 16.0f, more.Cy() + 20.0f},
                   16.0f, Tok::kOnSurfaceVariant, ms);
    for (int i = -1; i <= 1; i++) {
        kit.Dot(more.Cx(), more.Cy() + 6.0f * static_cast<float>(i), 2.0f,
                Tok::kOnSurfaceVariant, can_clear ? 1.0f : kDisabledContent);
    }
    if (can_clear) {
        AddHit(more, more_t, hits);
    } else {
        AddHit(more, {Id::ScopeMore, kLabelIndex}, hits);
        anchors.push_back({Id::ScopeMore, more.x0, more.y0 + 6.0f,
                           per_game_ok ? Lock::NoGameValues : Lock::NoGame, -1, more.Cx()});
    }
    scope_more_ = more;
    // Pointing at Per-Game while it is picked: how many values on the tab are this game's own,
    // in a tooltip under the toggle (owner, round 24: no line of its own; not over the section
    // buttons beside it).
    if (per_game_ok && model.scope == 1) {
        const auto e = kit.SegmentEdges(seg, opts);
        anchors.push_back({Id::Scope, e[1], seg.y1, Lock::None, 1, (e[1] + e[2]) * 0.5f,
                           GameValueCount(rows.size()), true});
    }
    return seg.x0;
}

void TabMenu::DrawScopeMenu(Kit& kit, const MenuModel& model, const MenuView& view,
                            const Rect& pane) {
    (void)model;
    if (view.open_menu != Id::ScopeMore || scope_more_.W() <= 0.0f) {
        return;
    }
    const std::vector<std::string> opts{LabelFor(Id::ScopeMore)};
    const float w = kit.TextWidth(Type::Label, opts[0]) + 72.0f;
    const float item = Kit::MenuItemHeight();
    const float y0 = scope_more_.y1 + 4.0f;
    const Rect box = kit.Menu({scope_more_.x1 - w, y0, scope_more_.x1,
                               y0 + item + 16.0f},
                              opts, -1, view.hover.id == Id::ScopeMore ? view.hover.index : -1);
    (void)pane;
    const Rect everything{0, 0, kPanelW, kPanelH};
    AddHit(box, {Id::None, kMenuAreaIndex}, everything); // the menu's own area eats clicks
    AddHit({box.x0, box.y0 + 8.0f, box.x1, box.y0 + 8.0f + item}, {Id::ScopeMore, 0}, everything);
}

void TabMenu::DrawRows(Kit& kit, const MenuModel& model, const MenuView& view, const Rect& pane) {
    if (view.tab == Tab::Settings && view.section == SettingsSection::Graphics &&
        model.mods.zip.open &&
        (model.mods.zip.target == ZipTarget::Shaders ||
         model.mods.zip.target == ZipTarget::LosslessDll)) { // AzaharVR
        DrawZip(kit, model.mods.zip, view, pane, pane.y1 - 8.0f);
        return;
    }
    const Rect c{pane.x0 + kPad, pane.y0 + kPad, pane.x1 - kPad, pane.y1 - kPad};
    float top = c.y0;
    if (TabHasScope(view.tab)) { // AzaharFrame reticle: Settings and Position
        const float scope_x0 = DrawScope(kit, model, view, c, pane);
        const float room = scope_x0 - kScopeGapX - c.x0;
        if (view.tab == Tab::Position) {
            // The two actions of CitraVR's Position tab (Reset) and of the right stick (Swap),
            // left of the scope control.
            const float bw = (room - 12.0f - 10.0f) * 0.5f; // filled: a wider gap to the toggle
            const Rect a{c.x0, top, c.x0 + bw, top + kControlH};
            const Rect b{a.x1 + 12.0f, top, a.x1 + 12.0f + bw, top + kControlH};
            const bool can_swap = RowApplies(Id::SwapScreens, model.core);
            kit.Button(a, ButtonStyle::Tonal, Sym::kRecenter, LabelFor(Id::ResetPosition),
                       StateOf(view, {Id::ResetPosition}));
            kit.Button(b, ButtonStyle::Tonal, Sym::kSwapVert, LabelFor(Id::SwapScreens),
                       StateOf(view, {Id::SwapScreens}, can_swap));
            AddHit(a, {Id::ResetPosition}, pane);
            if (can_swap) {
                AddHit(b, {Id::SwapScreens}, pane);
            }
        } else if (OnRowsPage(view)) { // back and the page's name, as the slot lists have them
            const Rect back{c.x0 - 4.0f, top, c.x0 + 44.0f, top + kControlH};
            kit.StateLayer(back, 24.0f, Tok::kOnSurfaceVariant, StateOf(view, {Id::SlotsBack}));
            kit.Icon(back.Cx(), back.Cy(), 24.0f, Sym::kArrowBack, false, Tok::kOnSurfaceVariant);
            AddHit(back, {Id::SlotsBack}, pane);
            const float name_x = back.x1 + 12.0f;
            kit.TextMid(name_x, back.Cy(), Type::Headline, Tok::kOnSurface,
                        kit.Fit(Type::Headline, LabelFor(RowOf(view.page)), c.x0 + room - name_x));
        } else {
            // AzaharFrame autosave: the section (General, Graphics, Immersive). AzaharVR: Console
            // before them; those with rows for the console, and none to pick from when that is
            // General alone; a target's index is the section's own value.
            std::vector<std::string> sections;
            std::vector<int> values;
            for (const SettingsSection section : kSectionOrder) {
                if (SectionShown(section, model)) {
                    const int i = static_cast<int>(section);
                    sections.push_back(
                        OptionsFor(Id::SettingsSection)[static_cast<std::size_t>(i)]);
                    values.push_back(i);
                }
            }
            if (sections.size() > 1) {
                const auto place = [&values](int value) {
                    const auto it = std::find(values.begin(), values.end(), value);
                    return it == values.end() ? -1 : static_cast<int>(it - values.begin());
                };
                const Rect seg{c.x0, top, c.x0 + kit.SegmentedWidth(sections, room),
                               top + kControlH};
                const int hover = view.hover.id == Id::SettingsSection ? view.hover.index : -1;
                const int pressed =
                    view.pressed.id == Id::SettingsSection ? view.pressed.index : -1;
                kit.Segmented(seg, sections, place(static_cast<int>(view.section)), place(hover),
                              place(pressed));
                const auto se = kit.SegmentEdges(seg, sections);
                for (std::size_t i = 0; i < sections.size(); i++) {
                    AddHit({se[i], seg.y0, se[i + 1], seg.y1}, {Id::SettingsSection, values[i]},
                           pane);
                }
            }
        }
        top += kControlH + kScopeRowsGap;
    }

    const std::vector<Row> rows = DrawnRows(view.tab, model, view.section, view.page);
    // The labels' column: as wide as the widest label of a row whose control starts at it (a
    // slider, a menu button, the offset). AzaharFrame menuux: a segmented button or a switch
    // starts after its own label, so a long label elsewhere does not squeeze it.
    float label_w = 0.0f;
    for (const Row& r : rows) {
        if (r.kind == RowKind::Slider || r.kind == RowKind::MenuButton ||
            r.kind == RowKind::Offset) {
            label_w = std::max(label_w, LabelRoom(kit, model, r.id)); // AzaharFrame useglobal
        }
    }
    const float control_x0 = c.x0 + label_w + kLabelGap;
    const Rect list{pane.x0, top, pane.x1, pane.y1 - 8.0f};
    // The Graphics section with pages is short: its rows stand closer where that shows them all.
    float row_h = kRowH;
    if (view.tab == Tab::Settings && view.section == SettingsSection::Graphics && HostHasPages() &&
        !OnRowsPage(view) && !rows.empty()) {
        const float fit = std::floor((list.y1 - list.y0) / static_cast<float>(rows.size()));
        row_h = fit >= kRowCloseH ? std::min(fit, kRowH) : kRowH;
    }
    const float content_h = row_h * static_cast<float>(rows.size());
    // Whole rows: the list scrolls in row steps, so no row shows cut at the top.
    const float max_scroll =
        std::max(0.0f, std::ceil((content_h - (list.y1 - list.y0)) / kRowH) * kRowH);
    layout.max_scroll = max_scroll;
    const float scroll = std::clamp(OnRowsPage(view)
                                        ? view.page_scroll[static_cast<std::size_t>(view.page)]
                                        : view.scroll[static_cast<std::size_t>(view.tab)],
                                    0.0f, max_scroll);
    kit.Clip(list);
    Rect open_anchor{};
    int open_selected = -1;
    DrawRowItems(kit, model, view, rows, c, list, top - scroll, control_x0, open_anchor,
                 open_selected, row_h);
    kit.ClearClip();
    DrawScrollbar(kit, view, list, pane.x1, content_h, max_scroll, scroll); // AzaharFrame scroll
    DrawOpenMenu(kit, model, view, pane, open_anchor, open_selected);
    DrawScopeMenu(kit, model, view, pane); // AzaharFrame reticle
}

// AzaharFrame kiu132: the rows of DrawRows from `y` (the Settings and Position tabs' lists, and the
// Angel's Aim page's), each `row_h` tall; returns where they end.
float TabMenu::DrawRowItems(Kit& kit, const MenuModel& model, const MenuView& view,
                            const std::vector<Row>& rows, const Rect& c, const Rect& list, float y,
                            float control_x0, Rect& open_anchor, int& open_selected,
                            float row_h) {
    for (const Row& r : rows) {
        const Rect row{c.x0 - 12.0f, y + 4.0f, c.x1 + 12.0f, y + row_h - 4.0f};
        const float cy = row.Cy();
        const Target whole{r.id};
        const bool enabled = r.Enabled();
        if (r.kind == RowKind::Header) {
            // AzaharFrame autosave: a divider and the group's name in the primary colour, at the
            // bottom of the row so it reads with the rows under it.
            kit.Line(c.x0, y + 20.0f, c.x1, y + 20.0f, 1.0f, Tok::kOutlineVariant);
            kit.TextSized(c.x0, y + 58.0f, 14.0f, true, Tok::kPrimary, LabelFor(r.id));
            y += row_h;
            continue;
        }
        if (r.id == Id::CalibrateAim) {
            // AzaharFrame kiu132: Check Aim: its label, then Reset (while this game has its own
            // map) and Start, as buttons.
            const bool can = model.aim_calibration_ok;
            AddHit(row, {r.id, kLabelIndex}, list);
            if (row.y1 > list.y0 && row.y0 < list.y1) {
                anchors.push_back({r.id, c.x0, std::max(row.y0, list.y0) + 6.0f, Lock::None});
            }
            kit.TextMid(c.x0, cy, Type::Body, Tok::kOnSurface, LabelFor(r.id), 0,
                        can ? 1.0f : kDisabledContent);
            const std::string start = "Start";
            const float sw = kit.TextWidth(Type::Label, start) + 48.0f;
            const Rect sb{c.x1 - sw, cy - 20.0f, c.x1, cy + 20.0f};
            kit.Button(sb, ButtonStyle::Tonal, 0, start, StateOf(view, {Id::CalibrateAim}, can));
            if (can) {
                AddHit({sb.x0, cy - 24.0f, sb.x1, cy + 24.0f}, {Id::CalibrateAim}, list);
            }
            if (model.aim_calibrated) {
                const std::string reset = LabelFor(Id::CalibrateAimReset);
                const float rw = kit.TextWidth(Type::Label, reset) + 24.0f;
                const Rect rb{sb.x0 - 8.0f - rw, sb.y0, sb.x0 - 8.0f, sb.y1};
                kit.Button(rb, ButtonStyle::Text, 0, reset,
                           StateOf(view, {Id::CalibrateAimReset}, can));
                if (can) {
                    AddHit({rb.x0, cy - 24.0f, rb.x1, cy + 24.0f}, {Id::CalibrateAimReset}, list);
                }
            }
            y += row_h;
            continue;
        }
        if (r.kind == RowKind::Button) {
            // AzaharFrame menuux: a full-width tonal button (Fill View), no label.
            const Rect b{c.x0, cy - 28.0f, c.x1, cy + 28.0f};
            if ((r.id == Id::DsMicBlow || r.id == Id::HostConsoleButton) && row.y1 > list.y0 &&
                row.y0 < list.y1) { // the tooltip, locked or not
                anchors.push_back({r.id, c.x0, std::max(row.y0, list.y0) + 6.0f, r.lock, -1, b.Cx()});
            }
            kit.Button(b, ButtonStyle::Tonal,
                       r.id == Id::DsMicBlow           ? char32_t{0}
                       : r.id == Id::FillView          ? Sym::kFitScreen
                       : r.id == Id::MoveScreensMode   ? Sym::kOpenWith // AzaharVR
                       : r.id == Id::DownloadThumbnails ? Sym::kDownload // AzaharVR
                       : r.id == Id::KiuBottomReset    ? Sym::kRecenter // AzaharFrame kiu131
                                                       : Sym::kTv,
                       LabelFor(r.id),
                       StateOf(view, whole, enabled), Type::Title);
            if (enabled || r.id == Id::HostConsoleButton) { // the host's: its lock's tooltip
                AddHit(b, whole, list);
            }
            y += row_h;
            continue;
        }
        const float own_x0 = c.x0 + LabelRoom(kit, model, r.id, view.tab) + kLabelGap; // useglobal
        const bool row_hit = r.kind == RowKind::Switch || r.kind == RowKind::Link;
        if (row.y1 > list.y0 && row.y0 < list.y1) {
            // AzaharFrame kiufire: Trigger Layout's label says what the chosen layout does.
            anchors.push_back({r.id, c.x0, std::max(row.y0, list.y0) + 6.0f, r.lock, -1, -1.0f,
                               r.id == Id::TriggerLayout ? ExplainOption(r.id, r.selected)
                                                         : std::string()});
        }
        if (row_hit && enabled) {
            kit.StateLayer(row, 16.0f, Tok::kOnSurface, StateOf(view, whole));
            AddHit(row, whole, list);
        } else {
            // The row itself (its label, and a disabled control): only the tooltip.
            AddHit(row, {r.id, kLabelIndex}, list);
        }
        // AzaharFrame fovaxis: with a note, the label a little higher and the note under it (a
        // list item's supporting text): "May Warp" in the error colour.
        const float label_y = r.note.empty() ? cy : cy - 11.0f;
        kit.TextMid(c.x0, label_y, Type::Body, Tok::kOnSurface, LabelFor(r.id), 0,
                    enabled ? 1.0f : kDisabledContent);
        if (const char* chip = RowChip(r.id, view.tab)) {
            const float x = c.x0 + kit.TextWidth(Type::Body, LabelFor(r.id)) + kRowChipGap;
            const float cw = kit.TextWidth(Type::Label, chip) + kRowChipPad * 2.0f;
            const Rect chip_r{x, label_y - kRowChipH * 0.5f, x + cw, label_y + kRowChipH * 0.5f};
            kit.Fill(chip_r, 8.0f, Tok::kSecondaryContainer, enabled ? 1.0f : kDisabledContent);
            kit.TextMid(chip_r.Cx(), chip_r.Cy(), Type::Label, Tok::kOnSecondaryContainer, chip, 1,
                        enabled ? 1.0f : kDisabledContent);
        }
        if (!r.note.empty()) {
            kit.TextSized(c.x0, cy + 20.0f, 14.0f, false,
                          r.note_warn ? Tok::kError : Tok::kOnSurfaceVariant, r.note, 0,
                          enabled ? 1.0f : kDisabledContent);
        }
        const Rect ctl{control_x0, cy - kControlH * 0.5f, c.x1, cy + kControlH * 0.5f};
        switch (r.kind) {
        case RowKind::Switch:
            kit.Switch(ctl, r.on, StateOf(view, whole, enabled));
            if (!r.value.empty()) { // AzaharFrame projdef: a note left of the switch
                kit.TextMid(ctl.x1 - 52.0f - 16.0f, cy, Type::Tooltip, Tok::kOnSurfaceVariant,
                            r.value, 2, enabled ? 1.0f : kDisabledContent);
            }
            break;
        case RowKind::Segmented: {
            const std::vector<std::string> own_opts =
                r.id == Id::RefreshRate       ? RefreshRateOptions(model.refresh_rates)
                : r.id == Id::BottomScreenReticle
                    ? BottomScreenReticleOptions(model.gaze_available)
                : r.id == Id::SecondScreen    ? SecondScreenOptions(model.core)
                : r.id == Id::TextureFilter   ? TextureFilterOptions(model.core)
                : r.id == Id::ColorCorrection ? ColorCorrectionOptions(model.core)
                : r.id == Id::Background // AzaharVR passthrough
                    ? BackgroundOptions(model.passthrough_ok)
                : r.id == Id::DepthEdges ? HostEdgeFills(model.core)
                    : std::vector<std::string>();
            const auto& opts = r.id == Id::SecondScreen || r.id == Id::Background ||
                                       (r.id == Id::DepthEdges && !own_opts.empty()) ||
                                       r.id == Id::RefreshRate ||
                                       r.id == Id::BottomScreenReticle ||
                                       r.id == Id::TextureFilter ||
                                       r.id == Id::ColorCorrection
                                   ? own_opts
                               : r.id == Id::DepthOn ? DepthOnOptions(model.depth_by_slot)
                                                     : OptionsFor(r.id);
            const float w = kit.SegmentedWidth(opts, ctl.x1 - own_x0);
            const Rect seg{ctl.x1 - w, ctl.y0, ctl.x1, ctl.y1};
            const int hover = view.hover.id == r.id ? view.hover.index : -1;
            const int pressed = view.pressed.id == r.id ? view.pressed.index : -1;
            kit.Segmented(seg, opts, r.selected, hover, pressed, !enabled);
            if (enabled) {
                const auto e = kit.SegmentEdges(seg, opts);
                for (int i = 0; i < static_cast<int>(opts.size()); i++) {
                    AddHit({e[static_cast<std::size_t>(i)], seg.y0, e[static_cast<std::size_t>(i + 1)],
                            seg.y1},
                           {r.id, i}, list);
                    // AzaharFrame xfergpu: a choice's own tooltip, over its segment
                    if (HasOptionTips(r.id) && row.y1 > list.y0 && row.y0 < list.y1) {
                        anchors.push_back({r.id, c.x0, std::max(row.y0, list.y0) + 6.0f, r.lock,
                                           i,
                                           (e[static_cast<std::size_t>(i)] +
                                            e[static_cast<std::size_t>(i + 1)]) *
                                               0.5f,
                                           r.id == Id::Background
                                               ? BackgroundOptionTip(model.passthrough_ok, i)
                                           : !HostExplainOption(r.id, i, model.core).empty()
                                               ? HostExplainOption(r.id, i, model.core)
                                               : ExplainOption(r.id, i)});
                    }
                }
            }
            break;
        }
        case RowKind::Slider: {
            const Rect sl{std::max(ctl.x0, ctl.x1 - 420.0f), row.y0, ctl.x1, row.y1};
            float t = r.t;
            std::string value = r.value;
            if (view.dragging == r.id) {
                // Held: where the beam is, at the slider's steps.
                const SliderRange range = SliderFor(r.id);
                const float v = range.min + std::round(view.drag_t * (range.max - range.min) /
                                                       range.step) * range.step;
                t = (v - range.min) / (range.max - range.min);
                value = SliderText(r.id, v);
            }
            const Target held{r.id};
            kit.Slider(sl, t, value,
                       view.dragging == r.id ? State::Pressed : StateOf(view, held, enabled),
                       r.stops);
            layout.sliders.push_back({r.id, sl.x0, sl.x1 - 80.0f});
            if (enabled) {
                AddHit(sl, whole, list);
            }
            if (r.id == Id::AutosaveEvery) {
                // AzaharFrame autosave: the stops' minutes under the track (they are uneven).
                const float x0 = sl.x0 + 2.0f, x1 = sl.x1 - 80.0f - 2.0f;
                for (std::size_t i = 0; i < kAutosaveEvery.size(); i++) {
                    const float sx = x0 + (x1 - x0) * static_cast<float>(i) / 4.0f;
                    kit.TextSized(sx, cy + 31.0f, 12.0f, false, Tok::kOnSurfaceVariant,
                                  std::to_string(kAutosaveEvery[i]), 1,
                                  enabled ? 1.0f : kDisabledContent);
                }
            }
            break;
        }
        case RowKind::MenuButton: {
            const std::vector<std::string> host_modes =
                r.id == Id::ImmersiveMode ? HostImmersiveChoices(model.core)
                : r.id == Id::ScreenShape ? HostScreenShapes(model.core)
                                          : std::vector<std::string>();
            const std::vector<std::string> own_opts =
                r.id == Id::InternalResolution ? ResolutionOptions(model.core)
                : r.id == Id::Shader           ? ShaderOptions(model.core)
                                               : host_modes;
            const auto& opts = (r.id == Id::InternalResolution || r.id == Id::Shader ||
                                !host_modes.empty())
                                   ? own_opts
                                   : OptionsFor(r.id);
            const Rect mb{std::max(ctl.x0, ctl.x1 - 420.0f), ctl.y0, ctl.x1, ctl.y1};
            const std::size_t sel =
                std::min(static_cast<std::size_t>(std::max(r.selected, 0)), opts.size() - 1);
            kit.MenuButton(mb, r.value.empty() ? opts[sel] : r.value, view.open_menu == r.id,
                           StateOf(view, whole, enabled),
                           r.id == Id::ImmersiveMode && r.value.empty() &&
                               static_cast<int>(sel) == RecommendedModeIndex(model)); // kiurec
            if (enabled) {
                AddHit(mb, whole, list);
            }
            if (view.open_menu == r.id) {
                open_anchor = mb;
                open_selected = r.selected;
            }
            break;
        }
        case RowKind::Offset: {
            // AzaharFrame menuux: Reset an outlined button as wide as its label (Material: 24 dp
            // each side), the value in the room left of it, cut to fit, 16 dp clear of it.
            const Target reset{Id::ImmersiveOffsetReset};
            const std::string& reset_label = LabelFor(Id::ImmersiveOffsetReset);
            const float rw = std::max(64.0f, kit.TextWidth(Type::Label, reset_label) + 48.0f);
            const Rect rb{ctl.x1 - rw, ctl.y0, ctl.x1, ctl.y1};
            const bool can = enabled && r.on;
            const State rs = StateOf(view, reset, can);
            kit.Stroke(rb, rb.H() * 0.5f, 1.0f, Tok::kOutline, can ? 1.0f : kDisabledContainer);
            kit.Button(rb, ButtonStyle::Text, 0, reset_label, rs);
            if (can) {
                AddHit(rb, reset, list);
            }
            const float room = rb.x0 - 16.0f - ctl.x0;
            kit.TextMid(rb.x0 - 16.0f, cy, Type::Value, Tok::kOnSurfaceVariant,
                        kit.Fit(Type::Value, r.value, room), 2);
            break;
        }
        case RowKind::Link:
            if (!r.value.empty()) {
                kit.TextMid(c.x1 - 36.0f, cy, Type::Value, Tok::kOnSurfaceVariant,
                            kit.Fit(Type::Value, r.value, std::max(80.0f, ctl.W() - 36.0f)), 2,
                            enabled ? 1.0f : kDisabledContent);
            }
            // AzaharFrame kiuaim: the Angel's Aim page is in the menu, as its rows' chevrons say
            kit.Icon(c.x1 - 12.0f, cy, 24.0f,
                     (r.id == Id::AngelsAimLink || r.id == Id::BrowseShader ||
                      r.id == Id::ImportLosslessDll || PageOf(r.id) != Page::Tabs)
                         ? Sym::kChevronRight
                                                                             : Sym::kOpenInNew,
                     false, Tok::kOnSurfaceVariant);
            break;
        case RowKind::Button:
        case RowKind::Header:
            break;
        }
        y += row_h;
    }
    return y;
}

// The open menu of a row's menu button (`open_anchor`, as DrawRowItems left it) over everything,
// its items before the rest in hit testing.
void TabMenu::DrawOpenMenu(Kit& kit, const MenuModel& model, const MenuView& view,
                           const Rect& pane, const Rect& open_anchor, int open_selected) {
    if (view.open_menu != Id::None && open_anchor.W() > 0.0f) {
        const bool resolution = view.open_menu == Id::InternalResolution;
        const bool shader_menu = view.open_menu == Id::Shader;
        const std::vector<std::string> host_modes =
            view.open_menu == Id::ImmersiveMode ? HostImmersiveChoices(model.core)
            : view.open_menu == Id::ScreenShape ? HostScreenShapes(model.core)
                                                : std::vector<std::string>();
        const std::vector<std::string> own_opts =
            resolution ? ResolutionOptions(model.core)
            : shader_menu ? ShaderOptions(model.core)
                          : host_modes;
        const std::vector<std::string>& opts = (resolution || shader_menu || !host_modes.empty())
                                                   ? own_opts
                                                   : OptionsFor(view.open_menu);
        const float item = Kit::MenuItemHeight();
        const float h = item * static_cast<float>(opts.size()) + 16.0f;
        float y0 = open_anchor.y1 + 4.0f;
        if (y0 + h > pane.y1) {
            y0 = std::max(pane.y0, open_anchor.y0 - 4.0f - h);
        }
        const int hover = view.hover.id == view.open_menu ? view.hover.index : -1;
        const Rect box = kit.Menu({open_anchor.x0, y0, open_anchor.x1, y0 + h}, opts, open_selected,
                                  hover,
                                  view.open_menu == Id::ImmersiveMode
                                      ? RecommendedModeIndex(model)
                                      : -1); // AzaharFrame kiurec
        const Rect everything{0, 0, kPanelW, kPanelH};
        AddHit(box, {Id::None, kMenuAreaIndex}, everything); // the menu's own area eats clicks
        for (int i = 0; i < static_cast<int>(opts.size()); i++) {
            AddHit({box.x0, box.y0 + 8.0f + item * static_cast<float>(i), box.x1,
                    box.y0 + 8.0f + item * static_cast<float>(i + 1)},
                   {view.open_menu, i}, everything);
            if (HasOptionTips(view.open_menu)) { // a choice's own tooltip, over its item
                anchors.push_back({view.open_menu, box.x0,
                                   box.y0 + 8.0f + item * static_cast<float>(i) + 6.0f, Lock::None, i,
                                   (box.x0 + box.x1) * 0.5f,
                                   !HostExplainOption(view.open_menu, i, model.core).empty()
                                       ? HostExplainOption(view.open_menu, i, model.core)
                                       : ExplainOption(view.open_menu, i)});
            }
        }
    }
}

// AzaharFrame kiuaim: `ids` as rows from `y`, for the Angel's Aim page (angels_aim_tab.cpp; Row
// and RowFor are this file's own).
float TabMenu::DrawAimRows(Kit& kit, const MenuModel& model, const MenuView& view,
                           const std::vector<Id>& ids, const Rect& c, const Rect& list, float y,
                           Rect& open_anchor, int& open_selected) {
    std::vector<Row> rows;
    float label_w = 0.0f;
    for (const Id id : ids) {
        rows.push_back(RowFor(id, model));
        if (rows.back().kind == RowKind::Slider || rows.back().kind == RowKind::MenuButton) {
            label_w = std::max(label_w, LabelRoom(kit, model, id, view.tab));
        }
    }
    return DrawRowItems(kit, model, view, rows, c, list, y, c.x0 + label_w + kLabelGap,
                        open_anchor, open_selected);
}

// The tooltip (owner option A: after the beam rests on a row) over the row's label.
// AzaharFrame scroll: one scrollbar for every list (it was a thin indicator only).
void TabMenu::DrawScrollbar(Kit& kit, const MenuView& view, const Rect& list, float right,
                            float content_h, float max_scroll, float scroll) {
    const Scrolling::Bar bar{list, right, content_h, max_scroll};
    if (!bar.Valid()) {
        return;
    }
    layout.bar = bar;
    const bool held = view.pressed.id == Id::Scrollbar;
    const bool wide = held || view.hover.id == Id::Scrollbar;
    if (wide) {
        // Material 3: the track shows with a beam on the bar; the thumb widens.
        kit.Fill(Scrolling::TrackRect(bar, true), Scrolling::kBarHoverW * 0.5f, Tok::kOnSurface, 0.08f);
    }
    const Rect thumb = Scrolling::ThumbRect(bar, scroll, wide);
    kit.Fill(thumb, thumb.W() * 0.5f, held ? Tok::kPrimary : Tok::kOnSurfaceVariant,
             held ? 1.0f : wide ? 0.72f : 0.38f);
    const Rect everything{0.0f, 0.0f, kPanelW, kPanelH};
    AddHit(Scrolling::HitRect(bar), {Id::Scrollbar}, everything);
}

void TabMenu::DrawTooltip(Kit& kit, const MenuModel& model, const MenuView& view,
                          const Rect& pane) {
    // An open menu covers the rows: only its own items' tooltips (HasOptionTips) show then.
    if (view.tooltip == Id::None ||
        (view.open_menu != Id::None &&
         (view.tooltip != view.open_menu || view.tooltip_index < 0))) {
        return;
    }
    // AzaharFrame xfergpu: the anchor of the index the beam rests on (a segment's own tooltip)
    // wins over the row's.
    const Anchor* found = nullptr;
    for (const Anchor& a : anchors) {
        if (a.id != view.tooltip) {
            continue;
        }
        if (a.index >= 0 && a.index == view.tooltip_index) {
            found = &a;
            break;
        }
        if (a.index < 0 && !found) {
            found = &a;
        }
    }
    if (found) {
        const Anchor& a = *found;
        const std::string text = !a.text.empty()       ? a.text
                                 : a.lock != Lock::None ? ExplainLock(a.lock)
                                                        : ExplainFor(a.id, model.core);
        if (text.empty()) {
            return;
        }
        // AzaharFrame fixes7: a line wider than the pane allows wraps (two lines at most for
        // the texts here), at most 0.8 of the pane wide.
        const float wrap_w = pane.W() * 0.8f;
        const bool wrap = kit.TextWidth(Type::Tooltip, text) + 20.0f > wrap_w;
        const float half =
            wrap ? wrap_w * 0.5f : kit.TextWidth(Type::Tooltip, text) * 0.5f + 10.0f;
        const float lx = a.cx >= 0.0f ? a.cx : a.x + kit.TextWidth(Type::Body, LabelFor(a.id)) * 0.5f;
        // (a text wider than the pane has no room to slide: centre it, never an inverted clamp)
        const float lo = pane.x0 + half + 4.0f, hi = pane.x1 - half - 4.0f;
        const float cx = hi < lo ? 0.5f * (pane.x0 + pane.x1) : std::clamp(lx, lo, hi);
        const auto tip = [&](float y, bool above) {
            if (wrap) {
                kit.TooltipWrapped(cx, y, text, above, wrap_w);
            } else {
                kit.Tooltip(cx, y, text, above);
            }
        };
        if (a.below) { // AzaharFrame reticle: under the scope toggle
            tip(a.y, false);
            return;
        }
        // Above the row; under it when the row is the first one shown.
        const bool above = a.y - 40.0f > pane.y0;
        tip(above ? a.y : a.y + kRowH - 16.0f, above);
        return;
    }
}

} // namespace FrameXr::Menu
