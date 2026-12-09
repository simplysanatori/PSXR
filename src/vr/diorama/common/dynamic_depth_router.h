// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR diorama: copied from Azahar VR src/common/dynamic_depth_router.h (fix/super-res-stabilise db2951904), unchanged.

// Automatic dynamic depth router for 2D retro diorama layers (inspired by RetroDepth's
// spatial spread, density, motion EMA, and stability hysteresis) plus Top-Down RPG Sprite Y-Sort
// and Ambilight edge-color sampling.

#pragma once

#include <array>
#include <cstdint>

#include "common/diorama_layers.h"

namespace Common::Diorama {

/// Role inferred for a 2D hardware layer from spatial & temporal cues.
enum class LayerRole : uint8_t {
    Default = 0,     ///< Keep hardware priority depth
    HudOverlay = 1,  ///< Sparse, static overlay (pulled toward screen plane)
    ActorSprite = 2, ///< Compact moving actor (protected by beta_depth, eligible for Y-sort)
    DeepScene = 3,   ///< Dense full-width playfield / backdrop (pushed slightly deeper)
};

/// Spatial & temporal measurements computed from one frame of a layer.
struct LayerMetrics {
    float coverage = 0.0f;    ///< Opaque pixel fraction [0, 1]
    float spread = 0.0f;      ///< Bounding-box area fraction [0, 1]
    float density = 0.0f;     ///< coverage / spread [0, 1]
    float sparsity = 0.0f;    ///< spread * (1 - density) — high for scattered HUD icons/text
    float centroid_x = 0.5f;  ///< Normalized [0, 1]
    float centroid_y = 0.5f;  ///< Normalized [0, 1]
    float bottom_y = 0.5f;    ///< Lowest opaque row [0, 1] (for Top-Down Y-Sort)
    float motion = 0.0f;      ///< Centroid displacement from previous frame
    bool has_pixels = false;
};

/// Measures spatial spread, density, centroid, bottom baseline, and coverage of one OwnedLayer.
/// Subsamples stride 2 on large frames for <0.1 ms CPU cost.
LayerMetrics MeasureLayer(const OwnedLayer& layer, uint32_t width, uint32_t height);

/// Stateful per-session dynamic depth router with EMA smoothing and hysteresis anti-flicker.
class DynamicDepthRouter {
public:
    static constexpr float kEmaAlpha = 0.14f;
    static constexpr uint32_t kHysteresisFrames = 10;
    static constexpr float kMaxAutoBias = 0.30f;

    void Reset();

    /// Updates internal EMA/hysteresis state for `stack` under `mode` and outputs per-layer
    /// normalized depth biases in [-kMaxAutoBias, +kMaxAutoBias].
    std::array<float, kMaxLayers> Update(const OwnedStack& stack, AutoDepthMode mode);

    LayerRole RoleOf(std::size_t layer_index) const;
    const LayerMetrics& MetricsOf(std::size_t layer_index) const;

private:
    struct Track {
        LayerMetrics last{};
        float ema_motion = 0.0f;
        float ema_bias = 0.0f;
        LayerRole role = LayerRole::Default;
        LayerRole candidate = LayerRole::Default;
        uint32_t candidate_frames = 0;
        bool initialized = false;
    };

    std::array<Track, kMaxLayers> tracks{};
};

} // namespace Common::Diorama
