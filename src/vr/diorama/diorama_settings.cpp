// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/diorama/diorama_settings.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "common/layer_depth.h"
#include "vr/log.h"
#include "vr/settings_keys.h"

namespace PSXR::VR::Diorama {
namespace {

/// menu_settings.h PerGameKey (not linked here: the menu library is above this one).
std::string GameKey(const std::string& key, const std::string& game) {
    return "Game/" + game + "/" + key;
}

double Number(const SettingsStore& s, const std::string& game, const char* key, double fallback) {
    const double global = s.GetDouble(key, fallback);
    return game.empty() ? global : s.GetDouble(GameKey(key, game), global);
}

bool IsFalse(const std::string& v) {
    return v == "false" || v == "disabled" || v == "no" || v == "0" || v == "off";
}

} // namespace

Common::Diorama::Config ReadConfig(const SettingsStore& s, const std::string& game) {
    using namespace Common::Diorama;
    Config c{};
    const auto level = static_cast<long>(
        std::lround(Number(s, game, Keys::kLayerSeparation, Keys::kLayerSeparationDefault)));
    c.depth_level = static_cast<uint32_t>(
        std::clamp<long>(level, 0, static_cast<long>(Common::LayerDepth::kMaxLevel)));
    // 3D Depth Off (host3d's switch for all 3D, 0 by default): no layers either, as the menu
    // greys their rows out.
    if (Number(s, game, Keys::kThreeDDepth, Keys::kThreeDDepthDefault) <= 0.0) {
        c.depth_level = 0;
    }
    c.style = std::lround(Number(s, game, Keys::kStereoStyle, Keys::kStereoStyleDefault)) ==
                      Keys::kStereoStyleDiorama
                  ? StereoStyle::Diorama3D
                  : StereoStyle::FlatStereo;
    c.volume = static_cast<VolumeMode>(std::clamp<long>(
        std::lround(Number(s, game, Keys::kLayerThickness, Keys::kLayerThicknessDefault)), 0, 3));
    c.shadow_mode = static_cast<uint32_t>(std::clamp<long>(
        std::lround(Number(s, game, Keys::kDioramaShadows, Keys::kDioramaShadowsDefault)), 0, 2));
    c.auto_depth = std::lround(Number(s, game, Keys::kAutoDepth, Keys::kAutoDepthDefault)) == 1
                       ? AutoDepthMode::Dynamic
                       : AutoDepthMode::Off;
    c.invert_depth = s.GetBool(Keys::kInvertDepth, Keys::kInvertDepthDefault);
    if (!game.empty()) {
        c.invert_depth = s.GetBool(GameKey(Keys::kInvertDepth, game), c.invert_depth);
    }
    return c;
}

StereoScreenRows ReadStereoScreen(const SettingsStore& s, const std::string& game) {
    StereoScreenRows r;
    r.dominant_eye = static_cast<uint32_t>(std::clamp<long>(
        std::lround(Number(s, game, Keys::kDominantEye, Keys::kDominantEyeDefault)), 0, 2));
    r.edge_fill = static_cast<uint32_t>(std::clamp<long>(
        std::lround(Number(s, game, Keys::kEdgeFill, Keys::kEdgeFillDefault)), 0, 3));
    if (r.edge_fill == 2) {
        r.edge_fill = Keys::kEdgeFillBlack; // Overscan: nothing beyond the picture here
    }
    return r;
}

bool LayersShown(const Common::Diorama::Config& cfg) {
    return cfg.depth_level > 0;
}

CoreLayersState StateFromOptions(const std::vector<CoreOptionInfo>& options) {
    bool layers = false;
    int has_3d = -1;
    static constexpr std::string_view kSuffix = "_has_3d";
    for (const CoreOptionInfo& o : options) {
        if (o.key == kLayersOption) {
            layers = true;
        } else if (o.key.size() > kSuffix.size() &&
                   o.key.compare(o.key.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0) {
            has_3d = IsFalse(o.value) ? 0 : 1;
        }
    }
    if (has_3d == 1) {
        return CoreLayersState::Has3D;
    }
    return has_3d == 0 && layers ? CoreLayersState::Is2D : CoreLayersState::None;
}

DioramaOptions::DioramaOptions(SettingsStore& settings_, std::string game_)
    : settings(settings_), game(std::move(game_)) {
    for (const char* key : {Keys::kLayerSeparation, Keys::kStereoStyle, Keys::kThreeDDepth}) {
        auto changed = [this](const std::string&, const SettingValue&) { Apply(); };
        subscriptions.push_back(settings.Subscribe(key, changed));
        if (!game.empty()) {
            subscriptions.push_back(settings.Subscribe(GameKey(key, game), changed));
        }
    }
}

DioramaOptions::~DioramaOptions() {
    for (int id : subscriptions) {
        settings.Unsubscribe(id);
    }
    CoreState().store(static_cast<int>(CoreLayersState::None));
}

void DioramaOptions::Attach(SetCoreOption set, GetCoreOptions get) {
    {
        std::scoped_lock lock{mutex};
        set_option = std::move(set);
        get_options = std::move(get);
        applied = -1;
        state = CoreLayersState::None;
    }
    if (!set_option) {
        CoreState().store(static_cast<int>(CoreLayersState::None));
        return;
    }
    Poll();
}

void DioramaOptions::Poll() {
    {
        std::scoped_lock lock{mutex};
        if (!get_options) {
            return;
        }
        const CoreLayersState now = StateFromOptions(get_options());
        if (now != state) {
            VR_LOG_INFO("diorama: the core says %s", now == CoreLayersState::Is2D   ? "2D, layers"
                                                     : now == CoreLayersState::Has3D ? "3D"
                                                                                     : "nothing");
        }
        state = now;
        CoreState().store(static_cast<int>(state));
    }
    Apply();
}

bool DioramaOptions::LayersOn() const {
    std::scoped_lock lock{mutex};
    return applied == 1;
}

void DioramaOptions::Apply() {
    std::scoped_lock lock{mutex};
    if (!set_option) {
        return;
    }
    const bool on =
        state == CoreLayersState::Is2D && LayersShown(ReadConfig(settings, game));
    if (applied == (on ? 1 : 0)) {
        return;
    }
    if (set_option(kLayersOption, on ? kOn : kOff)) {
        VR_LOG_INFO("diorama: %s %s", kLayersOption, on ? kOn : kOff);
    }
    applied = on ? 1 : 0;
}

} // namespace PSXR::VR::Diorama
