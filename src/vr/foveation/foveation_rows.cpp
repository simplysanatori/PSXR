// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR foveation: the menu rows (foveation_rows.h). Wording: Azahar VR's immersive_names.h.

#include "vr/foveation/foveation_rows.h"

#include <cmath>
#include <tuple>

#include "vr/foveation/foveation_state.h"

namespace PSXR::VR::Foveation {

using namespace PSXR::VR::UI;

namespace {

SettingRow Base(SettingId id, const char* key, RowKind kind, const char* label, const char* tooltip,
                double default_value) {
    SettingRow row;
    row.id = id;
    row.key = key;
    row.section = MenuSection::Display;
    row.kind = kind;
    row.label = label;
    row.tooltip = tooltip;
    row.stored = Stored::Int;
    row.default_value = default_value;
    row.scope = Scope::PerGame;
    row.consoles = Consoles::PS2; // the one core that answers GET_FOVEATION so far
    return row;
}

SettingRow UnderLevel(SettingRow row) {
    row.shown_with = SettingId::FoveatedRendering;
    row.shown_value = 0;
    row.shown_unless = true;
    return row;
}

std::vector<SettingOption> Rates() {
    return {{"Full", 0, {}}, {"1/2", 1, {}}, {"1/4", 2, {}}, {"1/8", 3, {}}, {"1/16", 4, {}}};
}

bool IsRow(SettingId id) {
    return id == SettingId::FoveatedRendering || id == SettingId::FoveationInnerRing ||
           id == SettingId::FoveationMiddleRing || id == SettingId::FoveationMiddleRate ||
           id == SettingId::FoveationOuterRate;
}

} // namespace

void AddRows(std::vector<SettingRow>& rows) {
    const Params& medium = kRingDefaults; // the default level's rings (foveation_settings.h)
    rows.push_back(Base(SettingId::FoveatedRendering, kLevelKey, RowKind::Segmented,
                        "Foveated Rendering",
                        "Lowers resolution outside where you look to save GPU time.",
                        kLevelDefault));
    rows.back().options = {{"Off", 0, {}}, {"Low", 1, {}}, {"Medium", 2, {}}, {"High", 3, {}}};
    for (const auto& [id, key, label, tooltip, value, lo, hi] :
         {std::tuple{SettingId::FoveationInnerRing, kInnerKey, "Inner Ring Size",
                     "Full resolution area around where you look.", medium.inner_pct,
                     kMinInnerPct, kMaxInnerPct},
          std::tuple{SettingId::FoveationMiddleRing, kMiddleKey, "Middle Ring Size",
                     "Outer edge of the middle ring. Everything beyond uses the outer resolution.",
                     medium.middle_pct, kMinMiddlePct, kMaxMiddlePct}}) {
        SettingRow r = UnderLevel(Base(id, key, RowKind::Slider, label, tooltip, value));
        r.minimum = lo;
        r.maximum = hi;
        r.step = 5;
        r.unit = "%";
        rows.push_back(std::move(r));
    }
    SettingRow middle_rate = UnderLevel(
        Base(SettingId::FoveationMiddleRate, kMiddleRateKey, RowKind::Segmented,
             "Middle Ring Resolution", "Detail in the middle ring. Lower fractions save more GPU time.",
             medium.middle_rate));
    middle_rate.options = Rates();
    rows.push_back(std::move(middle_rate));
    SettingRow outer_rate = UnderLevel(
        Base(SettingId::FoveationOuterRate, kOuterRateKey, RowKind::Segmented,
             "Outer Ring Resolution", "Detail past the middle ring. Lower fractions save more GPU time.",
             medium.outer_rate));
    outer_rate.options = Rates();
    rows.push_back(std::move(outer_rate));
}

Lock RowLock(const SettingRow& row, const SettingState& state) {
    if (!IsRow(row.id) || state.can_foveate) {
        return Lock::None;
    }
    return Lock::CannotFoveate;
}

void AfterWrite(SettingsStore& store, SettingId id, double value, Scope scope,
                const std::string& game) {
    if (id != SettingId::FoveatedRendering || value <= 0.0) {
        return;
    }
    const Params p = PresetParams(static_cast<int>(std::lround(value)));
    WriteSetting(store, SettingId::FoveationInnerRing, p.inner_pct, scope, game);
    WriteSetting(store, SettingId::FoveationMiddleRing, p.middle_pct, scope, game);
    WriteSetting(store, SettingId::FoveationMiddleRate, p.middle_rate, scope, game);
    WriteSetting(store, SettingId::FoveationOuterRate, p.outer_rate, scope, game);
}

} // namespace PSXR::VR::Foveation
