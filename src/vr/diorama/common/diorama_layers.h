// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR diorama: copied from Azahar VR src/common/diorama_layers.h (fix/super-res-stabilise db2951904), unchanged.

// Multi-layer 3D Diorama interchange types, concentric curved-plane math, and lock-free
// emulation-to-XR double-buffered layer mailbox.
//
// Designed for RetroDepth-style real 3D diorama rendering of 2D retro consoles (GB/GBC, GBA, DS 2D)
// inside AzaharVR's existing OpenXR projection layer pass (0 extra OpenXR layers).

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include "common/layer_depth.h"

namespace Common::Diorama {

/// Maximum hardware layers exported in a single DioramaStack (fits cleanly in a single 8-layer
/// VK_IMAGE_TYPE_2D array texture).
inline constexpr std::size_t kMaxLayers = 8;
inline constexpr uint16_t kOwnerNone = 0xFFFFu;

/// How 2D consoles present depth in VR.
enum class StereoStyle : uint32_t {
    FlatStereo = 0, ///< Existing left/right shifted scanlines on a quad
    Diorama3D = 1,  ///< Real curved multi-plane 3D geometry in the projection pass
};

/// 2.5D volume rendering mode for non-backdrop diorama layers (Phase 3).
enum class VolumeMode : uint32_t {
    Flat = 0,      ///< Single crisp plane per layer
    Slices = 1,    ///< GPU-instanced depth-stacked slices for solid thickness
    BasRelief = 2, ///< Per-pixel luminance relief + mirrored back face
    Extruded = 3,  ///< Single-batch silhouette side-wall extrusion
};

/// Automatic depth routing mode (Phase 3).
enum class AutoDepthMode : uint32_t {
    Off = 0,          ///< Fixed hardware priority depth
    Dynamic = 1,      ///< Spatial spread, density, and motion EMA/hysteresis router
    TopDownYSort = 2, ///< Dynamic + top-down RPG sprite Y-baseline sort
};

/// Stereo / diorama debug visualization tint (Phase 4).
enum class DebugTint : uint32_t {
    Off = 0,
    CyanRed = 1,   ///< Cyan left / Red right disparity check
    DepthHeat = 2, ///< Warm-near / cool-far depth heat map
    LayerId = 3,   ///< Distinct pastel tint per hardware layer bucket
};

/// Non-owning view of one extracted hardware RGBA8888 layer (ordered back-to-front in a stack).
struct LayerView {
    const uint32_t* pixels = nullptr; ///< RGBA8888 (or BGRA8888 if `bgra` is true)
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride_pixels = 0;
    bool bgra = false;
    float depth_norm = 0.0f; ///< 0.0 = screen plane (nearest), 1.0 = farthest backdrop
    uint8_t layer_id = 0;
    bool is_backdrop = false;
    bool is_hud = false;
    bool is_sprite = false;

    bool Valid() const {
        return pixels != nullptr && width > 0 && height > 0;
    }
};

/// Non-owning frame stack of up to kMaxLayers hardware layers (back-to-front: 0 = farthest).
struct StackView {
    uint32_t width = 0;
    uint32_t height = 0;
    std::array<LayerView, kMaxLayers> layers{};
    uint32_t count = 0;
    uint64_t serial = 0;
    /// A HUD drawn over the picture at its own size (PokeDaisy's), in front at the screen; none
    /// when its pixels are null.
    LayerView hud{};

    bool Valid() const {
        return count > 0 && width > 0 && height > 0;
    }
};

/// Owned snapshot of a frame's layers (RGBA8888 tightly packed) for thread-safe XR upload.
struct OwnedLayer {
    std::vector<uint32_t> pixels; ///< Always RGBA8888 (BGRA swizzled on publish)
    float depth_norm = 0.0f;
    uint8_t layer_id = 0;
    bool is_backdrop = false;
    bool is_hud = false;
    bool is_sprite = false;
};

struct OwnedStack {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t count = 0;
    uint64_t serial = 0;
    std::array<OwnedLayer, kMaxLayers> layers{};
    std::vector<uint32_t> hud; ///< RGBA8888, hud_width x hud_height (StackView::hud); empty: none
    uint32_t hud_width = 0;
    uint32_t hud_height = 0;

    bool Valid() const {
        return count > 0 && width > 0 && height > 0;
    }
};

/// Live rendering configuration shared between Settings/VR menu and DioramaRenderer.
struct Config {
    StereoStyle style = StereoStyle::FlatStereo;
    VolumeMode volume = VolumeMode::Flat;
    uint32_t shadow_mode = 0; ///< Shadows: 0 Off, 1 Soft, 2 Strong (front layers onto the ones behind)
    AutoDepthMode auto_depth = AutoDepthMode::Off;
    DebugTint debug_tint = DebugTint::Off;
    uint32_t depth_level = 0; ///< 0 = off, 1..6 = increasing physical depth span
    bool invert_depth = false;
    bool see_through_sky = false;
    uint32_t color_correction = 0; ///< 0 Off, 1 GBA, 2 GBC, 3 DS Lite, 4 DS Phat
    uint32_t shader_id = 0;        ///< 0 Off, 1..6/8 when Shader in Depth Layers is on
    float shader_strength = 1.0f;  ///< 0..1 shader intensity
    uint32_t slice_count = 4;        ///< Extra depth slices in Slices mode (1..8)
    float slice_thickness_m = 0.014f; ///< Total thickness per volume layer in meters
    float relief_strength_m = 0.012f; ///< Luminance bas-relief bulge in meters
    std::array<float, kMaxLayers> layer_depth_bias{}; ///< Per-layer bias in [-0.5, +0.5]
};

/// Converts BGRA8888 to RGBA8888.
constexpr uint32_t BgraToRgba(uint32_t px) {
    return (px & 0xFF00FF00u) | ((px & 0x00FF0000u) >> 16) | ((px & 0x000000FFu) << 16);
}

/// Computes the physical Z span (in meters) between screen plane (`depth_norm == 0`) and farthest
/// backdrop (`depth_norm == 1`), capped so binocular divergence never exceeds comfortable IPD
/// limits at the screen's viewing distance.
inline float ComputeSpanMeters(uint32_t depth_level, float screen_width_m, float screen_distance_m,
                               float ipd_m = 0.064f) {
    if (depth_level == 0 || !(screen_width_m > 0.0f) || !(screen_distance_m > 0.05f)) {
        return 0.0f;
    }
    const uint32_t clamped = std::min<uint32_t>(depth_level, Common::LayerDepth::kMaxLevel);
    // Levels 1-3 stay comfortable (4-12% of screen width); levels 4-6 stretch noticeably deeper
    // (20-48% of screen width) for players who want wider physical separation between layers.
    static constexpr std::array<float, 7> kSpanFactor{0.0f, 0.04f, 0.08f, 0.12f,
                                                      0.20f, 0.32f, 0.48f};
    const float desired = screen_width_m * kSpanFactor[clamped];
    // Comfort cap: keep every layer within 60% of viewing distance (never clips near the eyes even
    // when inverted) and bounded by half screen width / IPD scale.
    const float safe_ipd = std::clamp(ipd_m, 0.045f, 0.085f);
    const float max_by_dist = screen_distance_m * 0.60f;
    const float max_by_width = screen_width_m * 0.50f;
    const float comfort_cap = std::min(max_by_dist, std::max(max_by_width, safe_ipd * 8.0f));
    return std::min(desired, comfort_cap);
}

/// Physical Z offset (meters, in screen local space where -Z is behind the screen and +Z is toward
/// the viewer) for one layer in the diorama stack.
inline float LayerZOffsetMeters(const LayerView& layer, const Config& cfg, float span_m) {
    if (span_m <= 0.0f) {
        return 0.0f;
    }
    const float bias =
        layer.layer_id < kMaxLayers ? cfg.layer_depth_bias[layer.layer_id] : 0.0f;
    const float d = std::clamp(layer.depth_norm + bias, 0.0f, 1.0f);
    // Normal: HUD (d=0) stays at z=0, backdrop (d=1) recedes behind screen (-span_m).
    // Inverted: layers step out in front of the screen (+span_m * (1 - d) or +span_m * d).
    return cfg.invert_depth ? (span_m * (1.0f - d)) : (-span_m * d);
}

inline float LayerZOffsetMeters(const OwnedLayer& layer, const Config& cfg, float span_m) {
    LayerView v{};
    v.depth_norm = layer.depth_norm;
    v.layer_id = layer.layer_id;
    return LayerZOffsetMeters(v, cfg, span_m);
}

/// Computes a 3D point on a diorama layer in screen local space (`u, v` in [-1, 1], `z_offset` in
/// meters where negative is behind the screen). Matches `FrameXr::Vis::ScreenPoint` identically
/// when `z_offset == 0` so the front HUD sits seamlessly on the screen frame, while deeper layers
/// sit on concentric cylinders that never intersect or fold over.
inline std::array<float, 3> CurvedDioramaPoint(float u, float v, float width, float height,
                                               float curve_radius, float z_offset) {
    const float y = v * height * 0.5f;
    if (curve_radius <= 0.0f) {
        return {u * width * 0.5f, y, z_offset};
    }
    // Cylinder center is at (0, 0, +curve_radius) (behind viewer? Wait: ScreenPoint has
    // z = radius - radius * cos(phi) >= 0 at the edges, curving TOWARD the viewer at the edges,
    // so the axis sits at z = +curve_radius in front of the screen).
    // Moving a layer deeper (z_offset < 0) increases its radius to (curve_radius - z_offset),
    // preserving exact angular span phi so layers stay concentrically aligned without clipping.
    const float phi = u * width * 0.5f / curve_radius;
    const float r_layer = std::max(0.05f, curve_radius - z_offset);
    return {r_layer * std::sin(phi), y, curve_radius - r_layer * std::cos(phi)};
}

/// Thread-safe handoff mailbox from the emulation thread (GB/GBA/DS cores) to the XR thread
/// (ControllerModels / DioramaRenderer).
class Mailbox {
public:
    /// The HUD over the picture at its own size (StackView::hud) into `dst`, or none.
    static void CopyHud(const LayerView& src, OwnedStack& dst) {
        if (!src.Valid()) {
            dst.hud.clear();
            dst.hud_width = dst.hud_height = 0;
            return;
        }
        const uint32_t stride = src.stride_pixels > 0 ? src.stride_pixels : src.width;
        dst.hud_width = src.width;
        dst.hud_height = src.height;
        dst.hud.resize(static_cast<std::size_t>(src.width) * src.height);
        for (uint32_t y = 0; y < src.height; ++y) {
            const uint32_t* srow = src.pixels + static_cast<std::size_t>(y) * stride;
            uint32_t* drow = dst.hud.data() + static_cast<std::size_t>(y) * src.width;
            for (uint32_t x = 0; x < src.width; ++x) {
                drow[x] = src.bgra ? BgraToRgba(srow[x]) : srow[x];
            }
        }
    }

    /// How far (pixels) a layer's own colours are carried into the places a nearer layer covers:
    /// past the most two eyes see around an edge.
    static constexpr uint32_t kFillReach = 12;

    /// Each layer gets colours where a nearer one covers it (from its own nearest pixels on the
    /// row, at most kFillReach away): the game leaves every pixel to its top layer only, so apart
    /// in depth an eye saw past a near layer's edge into nothing (black slits, cut-off tiles).
    static void FillHidden(OwnedStack& st) {
        const uint32_t w = st.width;
        const uint32_t h = st.height;
        const auto opaque = [](uint32_t c) { return (c >> 24) >= 0x80; };
        thread_local std::vector<int32_t> left, right;
        left.resize(w);
        right.resize(w);
        for (uint32_t i = 0; i < st.count; ++i) {
            OwnedLayer& back = st.layers[i];
            if (back.is_hud || back.is_sprite || back.pixels.size() < std::size_t{w} * h) {
                continue;
            }
            for (uint32_t y = 0; y < h; ++y) {
                uint32_t* row = back.pixels.data() + std::size_t{y} * w;
                // the nearest opaque pixel of this layer to each side
                int32_t last = -1;
                for (uint32_t x = 0; x < w; ++x) {
                    if (opaque(row[x])) {
                        last = static_cast<int32_t>(x);
                    }
                    left[x] = last;
                }
                last = -1;
                for (uint32_t x = w; x-- > 0;) {
                    if (opaque(row[x])) {
                        last = static_cast<int32_t>(x);
                    }
                    right[x] = last;
                }
                for (uint32_t x = 0; x < w; ++x) {
                    if ((row[x] >> 24) != 0) {
                        continue;
                    }
                    bool covered = false; // by a nearer layer
                    for (uint32_t j = 0; j < st.count && !covered; ++j) {
                        const OwnedLayer& front = st.layers[j];
                        covered = j != i && front.depth_norm < back.depth_norm &&
                                  front.pixels.size() >= std::size_t{w} * h &&
                                  opaque(front.pixels[std::size_t{y} * w + x]);
                    }
                    if (!covered) {
                        continue;
                    }
                    const int32_t xi = static_cast<int32_t>(x);
                    const int32_t dl = left[x] >= 0 ? xi - left[x] : INT32_MAX;
                    const int32_t dr = right[x] >= 0 ? right[x] - xi : INT32_MAX;
                    const int32_t d = std::min(dl, dr);
                    if (d <= static_cast<int32_t>(kFillReach)) {
                        row[x] = row[dl <= dr ? left[x] : right[x]] | 0xFF000000u;
                    }
                }
            }
        }
    }

    /// Emulation thread: prepares pixels & hidden-edge fill lock-free into `back`, then swaps
    /// into `front` under the mutex so the XR thread is never stalled on CPU work.
    void Publish(const StackView& stack) {
        if (!stack.Valid()) {
            Clear();
            return;
        }
        OwnedStack& dst = back;
        dst.width = stack.width;
        dst.height = stack.height;
        dst.count = std::min<uint32_t>(stack.count, static_cast<uint32_t>(kMaxLayers));
        dst.serial = ++serial_counter;
        const std::size_t row_bytes = static_cast<std::size_t>(stack.width) * sizeof(uint32_t);
        const std::size_t total_px = static_cast<std::size_t>(stack.width) * stack.height;
        CopyHud(stack.hud, dst);
        for (uint32_t i = 0; i < dst.count; ++i) {
            const LayerView& src = stack.layers[i];
            OwnedLayer& out = dst.layers[i];
            out.depth_norm = src.depth_norm;
            out.layer_id = src.layer_id;
            out.is_backdrop = src.is_backdrop;
            out.is_hud = src.is_hud;
            out.is_sprite = src.is_sprite;
            out.pixels.resize(total_px);
            if (src.Valid()) {
                const uint32_t stride = src.stride_pixels > 0 ? src.stride_pixels : src.width;
                const uint32_t copy_w = std::min(src.width, stack.width);
                const uint32_t copy_h = std::min(src.height, stack.height);
                for (uint32_t y = 0; y < copy_h; ++y) {
                    const uint32_t* srow = src.pixels + static_cast<std::size_t>(y) * stride;
                    uint32_t* drow = out.pixels.data() + static_cast<std::size_t>(y) * stack.width;
                    if (src.bgra) {
                        for (uint32_t x = 0; x < copy_w; ++x) {
                            drow[x] = BgraToRgba(srow[x]);
                        }
                    } else {
                        std::memcpy(drow, srow, static_cast<std::size_t>(copy_w) * sizeof(uint32_t));
                    }
                    if (copy_w < stack.width) {
                        std::memset(drow + copy_w, 0,
                                    static_cast<std::size_t>(stack.width - copy_w) * sizeof(uint32_t));
                    }
                }
                for (uint32_t y = copy_h; y < stack.height; ++y) {
                    std::memset(out.pixels.data() + static_cast<std::size_t>(y) * stack.width, 0,
                                row_bytes);
                }
            } else {
                std::fill(out.pixels.begin(), out.pixels.end(), 0u);
            }
        }
        FillHidden(dst);
        {
            std::lock_guard lock(mutex);
            std::swap(front, back);
            live.store(true, std::memory_order_release);
        }
    }

    void Clear() {
        std::lock_guard lock(mutex);
        front.count = 0;
        front.width = 0;
        front.height = 0;
        live.store(false, std::memory_order_release);
    }

    bool HasFrame() const {
        return live.load(std::memory_order_acquire);
    }

    /// XR thread: copies the latest frame into `out` if its serial is newer than `out.serial`.
    /// Returns true if `out` holds a valid diorama frame.
    bool Snapshot(OwnedStack& out) const {
        if (!live.load(std::memory_order_acquire)) {
            return false;
        }
        std::lock_guard lock(mutex);
        if (!front.Valid()) {
            return false;
        }
        if (out.serial != front.serial) {
            out = front;
        }
        return out.Valid();
    }

private:
    mutable std::mutex mutex;
    OwnedStack front{};
    OwnedStack back{};
    uint64_t serial_counter = 0;
    std::atomic<bool> live{false};
};

/// Shared global Diorama state (config atomics + frame mailbox).
struct Shared {
    std::atomic<StereoStyle> style{StereoStyle::FlatStereo};
    std::atomic<VolumeMode> volume{VolumeMode::Flat};
    std::atomic<uint32_t> shadow_mode{0}; ///< 0 Off, 1 Soft, 2 Strong
    std::atomic<AutoDepthMode> auto_depth{AutoDepthMode::Off};
    std::atomic<DebugTint> debug_tint{DebugTint::Off};
    std::atomic<uint32_t> depth_level{0};
    std::atomic<bool> split_all_bg{false}; ///< GBA: split gen-3 one_map BGs onto separate planes
    std::atomic<uint32_t> color_correction{0}; ///< 0 Off, 1 GBA, 2 GBC, 3 DS Lite, 4 DS Phat
    std::atomic<uint32_t> shader_id{0};        ///< Active shader inside Depth Layers (0 = Off)
    std::atomic<float> shader_strength{1.0f};  ///< 0..1 shader intensity
    std::array<std::atomic<float>, kMaxLayers> layer_depth_bias{};
    Mailbox mailbox{};

    bool IsDioramaActive() const {
        return style.load(std::memory_order_relaxed) == StereoStyle::Diorama3D &&
               depth_level.load(std::memory_order_relaxed) > 0;
    }

    Config SnapshotConfig(bool invert_depth, bool see_through_sky) const {
        Config c{};
        c.style = style.load(std::memory_order_relaxed);
        c.volume = volume.load(std::memory_order_relaxed);
        c.shadow_mode = shadow_mode.load(std::memory_order_relaxed);
        c.auto_depth = auto_depth.load(std::memory_order_relaxed);
        c.debug_tint = debug_tint.load(std::memory_order_relaxed);
        c.depth_level = depth_level.load(std::memory_order_relaxed);
        c.invert_depth = invert_depth;
        c.see_through_sky = see_through_sky;
        c.color_correction = color_correction.load(std::memory_order_relaxed);
        c.shader_id = shader_id.load(std::memory_order_relaxed);
        c.shader_strength = shader_strength.load(std::memory_order_relaxed);
        for (std::size_t i = 0; i < kMaxLayers; ++i) {
            c.layer_depth_bias[i] = layer_depth_bias[i].load(std::memory_order_relaxed);
        }
        return c;
    }
};

inline Shared& Get() {
    static Shared shared;
    return shared;
}

} // namespace Common::Diorama
