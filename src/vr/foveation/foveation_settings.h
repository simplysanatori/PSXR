// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR foveation: the settings' keys and defaults (Azahar VR's settings.h vr_foveat*), and the
// rings a game gets from the store. No menu here: the XR side reads it too.

#pragma once

#include <string>

#include "vr/foveation/foveation_rings.h"
#include "vr/settings_store.h"

namespace PSXR::VR::Foveation {

/// The keys (Azahar's settings' names), per game.
inline constexpr const char* kLevelKey = "VR/foveated_rendering";
inline constexpr const char* kInnerKey = "VR/foveation_inner_radius";
inline constexpr const char* kMiddleKey = "VR/foveation_middle_radius";
inline constexpr const char* kMiddleRateKey = "VR/foveation_middle_rate";
inline constexpr const char* kOuterRateKey = "VR/foveation_outer_rate";
/// Azahar VR 1.4.1: Low on the Frame (and standalone headsets), Off on PC.
#if defined(__aarch64__)
inline constexpr int kLevelDefault = 1;
#else
inline constexpr int kLevelDefault = 0;
#endif
/// The ring rows' defaults: the default level's preset (Low's on the Frame), so the menu shows the rings the cores
/// get; where the default is Off, Medium's (Azahar's settings' defaults; a level picked writes its own).
inline constexpr Params kRingDefaults = PresetParams(kLevelDefault > 0 ? kLevelDefault : 2);

/// The rings the store holds for a game (its own values, else the global ones), as the cores get
/// them (EffectiveParams: the test switch, Low's own rings).
Params ReadParams(const SettingsStore& store, const std::string& game, bool can_foveate);

} // namespace PSXR::VR::Foveation
