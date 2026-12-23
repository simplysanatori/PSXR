// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/diorama/diorama_settings.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "common/layer_depth.h"
#include "vr/log.h"
#include "vr/post/shader_files.h"
#include "vr/settings_keys.h"

namespace PSXR::VR::Diorama {
namespace {

bool IsFalse(const std::string& v) {
    return v == "false" || v == "disabled" || v == "no" || v == "0" || v == "off";
}

} // namespace

Common::Diorama::Config ReadConfig(const SettingsStore& s, const std::string& game) {
    using namespace Common::Diorama;
    Config c{};
    const auto level = static_cast<long>(
        std::lround(DoubleFor(s, game, Keys::kLayerSeparation, Keys::kLayerSeparationDefault)));
    c.depth_level = static_cast<uint32_t>(
        std::clamp<long>(level, 0, static_cast<long>(Common::LayerDepth::kMaxLevel)));
    c.style = std::lround(DoubleFor(s, game, Keys::kStereoStyle, Keys::kStereoStyleDefault)) ==
                      Keys::kStereoStyleDiorama
                  ? StereoStyle::Diorama3D
                  : StereoStyle::FlatStereo;
    c.volume = static_cast<VolumeMode>(std::clamp<long>(
        std::lround(DoubleFor(s, game, Keys::kLayerThickness, Keys::kLayerThicknessDefault)), 0, 3));
    c.shadow_mode = static_cast<uint32_t>(std::clamp<long>(
        std::lround(DoubleFor(s, game, Keys::kDioramaShadows, Keys::kDioramaShadowsDefault)), 0, 2));
    c.auto_depth = std::lround(DoubleFor(s, game, Keys::kAutoDepth, Keys::kAutoDepthDefault)) == 1
                       ? AutoDepthMode::Dynamic
                       : AutoDepthMode::Off;
    c.invert_depth = BoolFor(s, game, Keys::kInvertDepth, Keys::kInvertDepthDefault);
    // Azahar's rule (citra_qt.cpp): the Shader inside the layers while Shader in the Diorama is on,
    // at Shader Strength. 3D Style Stereo Screen is the screen itself, which the Shader always is on.
    // Azahar leaves Custom out; layer_shader.cpp draws it.
    const bool in_layers = c.style != StereoStyle::Diorama3D ||
                           BoolFor(s, game, Keys::kDioramaShader, Keys::kDioramaShaderDefault);
    const long shader = std::lround(DoubleFor(s, game, Keys::kShader, Keys::kShaderDefault));
    c.shader_id = in_layers && shader > 0 && shader <= 8 ? static_cast<uint32_t>(shader) : 0u;
    c.shader_strength = std::clamp(
        static_cast<float>(DoubleFor(s, game, Keys::kShaderStrength, Keys::kShaderStrengthDefault) / 100.0),
        0.0f, 1.0f);
    if (c.shader_id == static_cast<uint32_t>(Post::PostShaderId::Custom)) {
        c.shader_strength = 1.0f; // the row isn't shown for a file (Azahar)
    }
    return c;
}

LayerShaderParams ReadLayerShader(const SettingsStore& s, const std::string& game) {
    const Common::Diorama::Config c = ReadConfig(s, game);
    LayerShaderParams p;
    if (!LayersShown(c)) {
        return p;
    }
    p.shader = c.shader_id;
    p.strength = c.shader_strength;
    if (p.shader == static_cast<uint32_t>(Post::PostShaderId::Custom)) {
        p.custom = Post::ResolveCustomShader(StringFor(s, game, Keys::kCustomShader, ""));
    }
    return p;
}

StereoScreenRows ReadStereoScreen(const SettingsStore& s, const std::string& game) {
    StereoScreenRows r;
    r.dominant_eye = static_cast<uint32_t>(std::clamp<long>(
        std::lround(DoubleFor(s, game, Keys::kDominantEye, Keys::kDominantEyeDefault)), 0, 2));
    r.edge_fill = static_cast<uint32_t>(std::clamp<long>(
        std::lround(DoubleFor(s, game, Keys::kEdgeFill, Keys::kEdgeFillDefault)), 0, 3));
    if (r.edge_fill == 2) {
        r.edge_fill = Keys::kEdgeFillBlack; // Overscan, which isn't offered (settings_keys.h)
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
    for (const char* key : {Keys::kLayerSeparation, Keys::kStereoStyle}) {
        auto changed = [this](const std::string&, const SettingValue&) { Apply(); };
        subscriptions.push_back(settings.Subscribe(key, changed));
        if (!game.empty()) {
            subscriptions.push_back(settings.Subscribe(PerGameKey(key, game), changed));
        }
    }
    if (!game.empty()) { // the menu's next look has the other rows already: no wait for a Poll
        subscriptions.push_back(
            settings.Subscribe(PerGameKey(Keys::kGameType, game),
                               [this](const std::string&, const SettingValue&) { Decide(); }));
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
        said = state = CoreLayersState::None;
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
        said = StateFromOptions(get_options());
    }
    Decide();
}

CoreLayersState DioramaOptions::StateNow() const {
    if (said == CoreLayersState::None) {
        return said;
    }
    switch (GameTypeOf(settings, game)) {
    case Keys::kGameType2D:
        return CoreLayersState::Is2D;
    case Keys::kGameType3D:
        return CoreLayersState::Has3D;
    default:
        break;
    }
    // A 3D game's title screens and menus come before the core has seen its 3D: no layers there
    // that would go when the game starts (stereo_screen.cpp keeps what it was the last time).
    if (!game.empty() && settings.GetBool(PerGameKey(Keys::kSeen3D, game), false)) {
        return CoreLayersState::Has3D;
    }
    return said;
}

void DioramaOptions::Decide() {
    {
        std::scoped_lock lock{mutex};
        const CoreLayersState now = StateNow();
        if (now != state) {
            VR_LOG_INFO("diorama: the game is %s", now == CoreLayersState::Is2D   ? "2D, layers"
                                                   : now == CoreLayersState::Has3D ? "3D"
                                                                                   : "nothing yet");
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
