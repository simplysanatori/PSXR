// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_host.h"

#include <algorithm>
#include <cmath>

#include "vr/log.h"
#include "vr/menu/menu_settings_3d.h"
#include "vr/shared_menu/menu_rows.h"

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
    s.three_d = host.three_d;
    s.immersive_ok = host.three_d.immersive_ok;
    return s;
}

/// The row's value as Azahar's model has it (a choice's index, a switch, a slider's value).
int ModelValue(const UI::SettingState& s, SettingId id) {
    return static_cast<int>(std::lround(s.Get(id)));
}

/// A row's setting is shown when PSXR's own rules show it unlocked (menu_settings.cpp
/// IsShown, GetLock): Azahar's menu has no words for PSXR's locks, so a locked row hides (3D
/// Depth at Off, a 3D row the core's mode has no option for). The rules read the values of the
/// scope the row writes: a Per-Game row in Per-Game the game's (its 3D Conversion), a global
/// row the global ones. The scope isn't a lock here: as Azahar's, a global row shows in
/// Per-Game too and writes the global value (SetSetting).
bool SettingShown(const UI::SettingState& s, SettingId id) {
    const UI::SettingRow& row = UI::GetSettingRow(id);
    UI::SettingState in = s;
    if (row.scope == UI::Scope::Global) {
        in.scope = UI::Scope::Global;
    }
    return UI::IsShown(row, in) && UI::GetLock(row, in) == UI::Lock::None;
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
    }
    m.passthrough_ok = host.passthrough_ok;
    m.quick_load_available = host.quick_save;
    m.save_slots.clear();
    for (int i = 0; i < kSlots; i++) {
        m.save_slots.push_back({i + 1, host.slots[static_cast<std::size_t>(i)], false});
    }
    m.games.list = host.games;
    m.games.running = host.running;
    // The rows' values (menu_rows.h): the game's in Per-Game, else the global ones.
    m.menu_pauses_game = s.IsOn(SettingId::MenuPausesGame);
    m.games.download_covers = s.IsOn(SettingId::DownloadGameCovers);
    m.depth_3d = ModelValue(s, SettingId::ThreeDDepth);
    m.synthetic_3d = std::clamp(ModelValue(s, SettingId::ThreeDConversion), 0, 2);
    m.hud_depth = ModelValue(s, SettingId::HudDepth);
    m.convergence = ModelValue(s, SettingId::Convergence);
    // Which rows show: the table's, each by PSXR's own rules; the tiles while a game runs.
    m.core.host_rows = {};
    m.core.host_tabs = 0;
    for (const RowEntry& r : Rows()) {
        bool shown = false;
        if (r.setting == SettingId::None) {
            shown = playing && (r.id != Id::SwitchToFlat || host.can_flat) &&
                    (r.id != Id::AzaharWindow || host.can_window);
        } else {
            shown = SettingShown(s, r.setting);
            const UI::SettingRow& row = UI::GetSettingRow(r.setting);
            const auto i = static_cast<std::size_t>(r.id);
            m.game_value[i] = playing && row.scope == UI::Scope::PerGame &&
                              s.values.own.test(static_cast<std::size_t>(r.setting));
            if (m.game_value[i] && m.scope == 0) {
                m.locked[i] = Menu::Lock::GameValue;
            }
        }
        ShowRow(m.core, r.id, shown);
    }
    ShowTab(m.core, Menu::Tab::Main, playing);
    ShowTab(m.core, Menu::Tab::Settings, true);
    // PSXR covers: Azahar's Games header over Download Game Covers
    ShowRow(m.core, Id::GamesHeader, SettingShown(s, SettingId::DownloadGameCovers));
}

void SetSetting(SettingsStore& store, const HostState& host, int scope, Menu::Id id, int value,
                std::vector<Event>* events) {
    const RowEntry* entry = FindRow(id);
    if (!entry || entry->setting == SettingId::None) {
        VR_LOG_WARNING("menu: %s has no setting in PSXR", Menu::LabelFor(id).c_str());
        return;
    }
    const UI::SettingRow& row = UI::GetSettingRow(entry->setting);
    double stored = value;
    switch (id) {
    case Id::MenuPausesGame:
    case Id::DownloadGameCovers:
        stored = value != 0 ? 1.0 : 0.0;
        break;
    case Id::Synthetic3d:
        stored = std::clamp(value, 0, 2); // Off, Z-Buffer 3D, Geometry 3D: PSXR's values too
        break;
    default: // the sliders: Azahar's ranges are PSXR's (3D Depth 0-100, HUD Depth, Convergence)
        stored = std::clamp(static_cast<double>(value), row.minimum, row.maximum);
        break;
    }
    const bool per_game =
        scope == 1 && !host.game.empty() && row.scope == UI::Scope::PerGame;
    UI::WriteSetting(store, entry->setting, stored,
                     per_game ? UI::Scope::PerGame : UI::Scope::Global, host.game);
    VR_LOG_INFO("menu: %s = %g (%s)", row.key.c_str(), stored, per_game ? "this game" : "global");
    events->push_back({Action::SettingChanged, 0, {}, entry->setting});
}

void UseGlobal(SettingsStore& store, const HostState& host, Menu::Id id,
               std::vector<Event>* events) {
    const RowEntry* entry = FindRow(id);
    if (!entry || entry->setting == SettingId::None || host.game.empty()) {
        return;
    }
    const UI::SettingRow& row = UI::GetSettingRow(entry->setting);
    store.Erase(PerGameKey(row.key, host.game));
    VR_LOG_INFO("menu: %s follows the global value again", row.key.c_str());
    events->push_back({Action::SettingChanged, 0, {}, entry->setting});
}

} // namespace PSXR::VR::SharedMenu
