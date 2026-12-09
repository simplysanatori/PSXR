// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR diorama: copied from Azahar VR src/common/dynamic_depth_router.cpp (fix/super-res-stabilise db2951904), unchanged.

#include "common/dynamic_depth_router.h"

#include <algorithm>
#include <cmath>

namespace Common::Diorama {
namespace {

constexpr uint32_t kAlphaThresh = 16u;

LayerRole ClassifyLayer(const OwnedLayer& layer, const LayerMetrics& m, float ema_motion) {
    if (!m.has_pixels || layer.is_backdrop) {
        return LayerRole::DeepScene;
    }
    if (layer.is_hud) {
        return LayerRole::HudOverlay;
    }
    // Compact-motion protection (RetroDepth beta_depth idea): compact moving actors (characters,
    // projectiles) stay in the ActorSprite role rather than getting mistaken for static HUD.
    if (layer.is_sprite) {
        return LayerRole::ActorSprite;
    }
    if (m.coverage < 0.18f && m.spread < 0.25f && ema_motion > 0.004f) {
        return LayerRole::ActorSprite;
    }
    // Static, sparse, wide-spread elements (status bars, hearts, score text across top/bottom)
    if (m.coverage < 0.22f && m.sparsity > 0.20f && ema_motion < 0.0025f) {
        return LayerRole::HudOverlay;
    }
    // Dense full-frame backgrounds
    if (m.coverage > 0.65f && m.density > 0.70f) {
        return LayerRole::DeepScene;
    }
    return LayerRole::Default;
}

float TargetBiasForRole(LayerRole role, const LayerMetrics& m, AutoDepthMode mode) {
    (void)m;
    (void)mode;
    switch (role) {
    case LayerRole::HudOverlay:
        return -0.22f; // Pull closer to screen plane (depth_norm -> 0)
    case LayerRole::DeepScene:
        return +0.12f; // Push dense scenery slightly deeper
    case LayerRole::ActorSprite:
        // Sprites stay on what they stand on (the cores put them there): any push of their own
        // and each eye sees them somewhere else on it (owner's headset test, 2026-12-05)
        return 0.0f;
    case LayerRole::Default:
    default:
        return 0.0f;
    }
}

} // namespace

LayerMetrics MeasureLayer(const OwnedLayer& layer, uint32_t width, uint32_t height) {
    LayerMetrics m{};
    if (width == 0 || height == 0 ||
        layer.pixels.size() < static_cast<std::size_t>(width) * height) {
        return m;
    }
    const uint32_t step = (width >= 160 && height >= 144) ? 2u : 1u;
    uint32_t total_samples = 0;
    uint32_t opaque_samples = 0;
    uint32_t min_x = width;
    uint32_t max_x = 0;
    uint32_t min_y = height;
    uint32_t max_y = 0;
    double sum_x = 0.0;
    double sum_y = 0.0;

    for (uint32_t y = 0; y < height; y += step) {
        const std::size_t row = static_cast<std::size_t>(y) * width;
        for (uint32_t x = 0; x < width; x += step) {
            ++total_samples;
            const uint32_t px = layer.pixels[row + x];
            if ((px >> 24) >= kAlphaThresh) {
                ++opaque_samples;
                min_x = std::min(min_x, x);
                max_x = std::max(max_x, x);
                min_y = std::min(min_y, y);
                max_y = std::max(max_y, y);
                sum_x += static_cast<double>(x);
                sum_y += static_cast<double>(y);
            }
        }
    }

    if (opaque_samples == 0 || total_samples == 0) {
        return m;
    }
    m.has_pixels = true;
    m.coverage = static_cast<float>(opaque_samples) / static_cast<float>(total_samples);
    const float bbox_w = static_cast<float>(max_x - min_x + step) / static_cast<float>(width);
    const float bbox_h = static_cast<float>(max_y - min_y + step) / static_cast<float>(height);
    m.spread = std::clamp(bbox_w * bbox_h, 1e-4f, 1.0f);
    m.density = std::clamp(m.coverage / m.spread, 0.0f, 1.0f);
    m.sparsity = m.spread * (1.0f - m.density);
    m.centroid_x = static_cast<float>(sum_x / (static_cast<double>(opaque_samples) * width));
    m.centroid_y = static_cast<float>(sum_y / (static_cast<double>(opaque_samples) * height));
    m.bottom_y = static_cast<float>(max_y + 1) / static_cast<float>(height);
    return m;
}

void DynamicDepthRouter::Reset() {
    tracks = {};
}

std::array<float, kMaxLayers> DynamicDepthRouter::Update(const OwnedStack& stack,
                                                         AutoDepthMode mode) {
    std::array<float, kMaxLayers> biases{};
    if (mode == AutoDepthMode::Off || !stack.Valid()) {
        return biases;
    }

    const uint32_t count = std::min<uint32_t>(stack.count, static_cast<uint32_t>(kMaxLayers));
    for (uint32_t i = 0; i < count; ++i) {
        const OwnedLayer& layer = stack.layers[i];
        Track& tr = tracks[i];
        LayerMetrics m = MeasureLayer(layer, stack.width, stack.height);
        if (tr.initialized && tr.last.has_pixels && m.has_pixels) {
            m.motion = std::hypot(m.centroid_x - tr.last.centroid_x,
                                  m.centroid_y - tr.last.centroid_y);
            tr.ema_motion = tr.ema_motion * (1.0f - kEmaAlpha) + m.motion * kEmaAlpha;
        } else {
            tr.ema_motion = 0.0f;
        }
        tr.last = m;

        const LayerRole proposed = ClassifyLayer(layer, m, tr.ema_motion);
        if (!tr.initialized) {
            tr.role = proposed;
            tr.candidate = proposed;
            tr.candidate_frames = 0;
            tr.ema_bias = TargetBiasForRole(tr.role, m, mode);
            tr.initialized = true;
        } else if (proposed == tr.role) {
            tr.candidate = proposed;
            tr.candidate_frames = 0;
        } else {
            if (proposed == tr.candidate) {
                ++tr.candidate_frames;
            } else {
                tr.candidate = proposed;
                tr.candidate_frames = 1;
            }
            if (tr.candidate_frames >= kHysteresisFrames) {
                tr.role = proposed;
                tr.candidate_frames = 0;
            }
        }

        const float target = TargetBiasForRole(tr.role, m, mode);
        tr.ema_bias = tr.ema_bias * (1.0f - kEmaAlpha) + target * kEmaAlpha;
        biases[i] = std::clamp(tr.ema_bias, -kMaxAutoBias, kMaxAutoBias);
    }
    // Sprites move with the surface they stand on (the nearest scene layer at or behind them)
    for (uint32_t i = 0; i < count; ++i) {
        const OwnedLayer& sprite = stack.layers[i];
        if (!sprite.is_sprite) {
            continue;
        }
        float best = 2.0f;
        for (uint32_t j = 0; j < count; ++j) {
            const OwnedLayer& s = stack.layers[j];
            if (j != i && !s.is_sprite && !s.is_hud && s.depth_norm >= sprite.depth_norm &&
                s.depth_norm < best) {
                best = s.depth_norm;
                biases[i] = biases[j];
            }
        }
    }
    return biases;
}

LayerRole DynamicDepthRouter::RoleOf(std::size_t layer_index) const {
    return layer_index < kMaxLayers ? tracks[layer_index].role : LayerRole::Default;
}

const LayerMetrics& DynamicDepthRouter::MetricsOf(std::size_t layer_index) const {
    static const LayerMetrics kEmpty{};
    return layer_index < kMaxLayers ? tracks[layer_index].last : kEmpty;
}

} // namespace Common::Diorama
