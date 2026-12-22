// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR foveation: the rings a game gets from the store (foveation_settings.h).

#include "vr/foveation/foveation_settings.h"

#include <cmath>

namespace PSXR::VR::Foveation {

Params ReadParams(const SettingsStore& store, const std::string& game, bool can_foveate) {
    const Params& medium = kRingDefaults;
    const auto u = [&](const char* key, double fallback) {
        const double v = DoubleFor(store, game, key, fallback);
        return v > 0.0 ? static_cast<std::uint32_t>(std::lround(v)) : 0u;
    };
    return EffectiveParams(u(kLevelKey, kLevelDefault), can_foveate, u(kInnerKey, medium.inner_pct),
                           u(kMiddleKey, medium.middle_pct), u(kMiddleRateKey, medium.middle_rate),
                           u(kOuterRateKey, medium.outer_rate));
}

} // namespace PSXR::VR::Foveation
