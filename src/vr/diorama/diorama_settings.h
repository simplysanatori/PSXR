// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: the Diorama's settings (settings_keys.h, the menu's rows in menu_settings.cpp) as
// Azahar's Common::Diorama::Config, and the core option that makes a core hand over its layers.
//
// A core says whether the game is 2D with a core option `<prefix>_has_3d` (WAVE2-CONTRACT.md): it
// declares the option and sets its value with RETRO_ENVIRONMENT_SET_VARIABLE once it knows the
// game; the value is read back (its default until then); "false" means 2D. The core takes `psxr_layers` =
// enabled only while the game is 2D and Layer Separation is above 0, so a 3D game, or Layer
// Separation Off, costs nothing.

#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "common/diorama_layers.h"
#include "vr/diorama/core_layers_state.h"
#include "vr/diorama/layer_shader.h"
#include "vr/settings_store.h"

namespace PSXR::VR::Diorama {

/// The core option and its values.
inline constexpr const char* kLayersOption = "psxr_layers";
inline constexpr const char* kOn = "enabled";
inline constexpr const char* kOff = "disabled";

/// The settings as Azahar's Config (`game`: the per-game key; empty: the global values).
Common::Diorama::Config ReadConfig(const SettingsStore& settings, const std::string& game);
/// The same shader for layer_shader.h, with Custom's file.
LayerShaderParams ReadLayerShader(const SettingsStore& settings, const std::string& game);
/// 3D Style Stereo Screen's own rows (Azahar's Config has none: its cores do it).
struct StereoScreenRows {
    uint32_t dominant_eye = 0; ///< Common::LayerDepth::DominantEye
    uint32_t edge_fill = 3;    ///< Common::LayerDepth::EdgeMode (a stored Overscan reads as Black)
};
StereoScreenRows ReadStereoScreen(const SettingsStore& settings, const std::string& game);

/// Layer Separation above 0 (ReadConfig gives 0 while 3D Depth is Off): the layers are shown, as 3D Style says (Stereo Screen: moved sideways
/// per eye on the screen; Diorama: Azahar's IsDioramaActive, each at its own distance).
bool LayersShown(const Common::Diorama::Config& cfg);

/// By Role's biases with the cores' word on what is the HUD: they mark theirs, so a layer without
/// the mark is never pulled forward as one. The router takes a still wall with holes for a HUD
/// (Castlevania's, which came with the character on it in front of the ground).
template <std::size_t N>
void KeepSceneBack(const Common::Diorama::OwnedStack& by_id, std::array<float, N>& bias) {
    for (std::size_t i = 0; i < N && i < by_id.layers.size(); i++) {
        if (!by_id.layers[i].is_hud && bias[i] < 0.0f) {
            bias[i] = 0.0f;
        }
    }
}

/// A core's option and its value now (the core's own, SET_VARIABLE, else its default).
struct CoreOptionInfo {
    std::string key;
    std::string value;
};
/// From a core's options: None, Has3D or Is2D.
CoreLayersState StateFromOptions(const std::vector<CoreOptionInfo>& options);

/// Sets psxr_layers on the running core from the settings and the core's state (as StereoScreen
/// sets the PS2 stereo option).
class DioramaOptions {
public:
    using SetCoreOption = std::function<bool(const std::string& key, const std::string& value)>;
    using GetCoreOptions = std::function<std::vector<CoreOptionInfo>()>;

    DioramaOptions(SettingsStore& settings, std::string game);
    ~DioramaOptions();
    DioramaOptions(const DioramaOptions&) = delete;
    DioramaOptions& operator=(const DioramaOptions&) = delete;

    /// The running core (empty functions: none). Reads its state and sets the option.
    void Attach(SetCoreOption set, GetCoreOptions get);
    /// Reads the core's state again (it sets `<prefix>_has_3d` once it knows the game); the core's
    /// thread, every second or so.
    void Poll();
    /// Whether psxr_layers is on now.
    bool LayersOn() const;

private:
    void Apply();
    /// `said` with the game's Game Type and what is known of it, `mutex` held.
    CoreLayersState StateNow() const;
    void Decide();

    SettingsStore& settings;
    const std::string game;
    mutable std::mutex mutex;
    SetCoreOption set_option;
    GetCoreOptions get_options;
    CoreLayersState said = CoreLayersState::None; ///< the core's word, as Poll read it last
    CoreLayersState state = CoreLayersState::None;
    int applied = -1; ///< the value last set: 0 off, 1 on
    std::vector<int> subscriptions;
};

} // namespace PSXR::VR::Diorama
