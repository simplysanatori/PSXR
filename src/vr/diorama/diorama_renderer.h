// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR diorama: Azahar VR src/frame_xr/vis/diorama_renderer.h (fix/super-res-stabilise db2951904).
// Everything up to the shaders is Azahar's, unchanged. Changed for PSXR (see DioramaRenderer):
// the GLSL moved to shaders/*.vert|frag (compiled ahead, diorama_spv.h); the class takes C Vulkan
// handles (no vulkan.hpp here); the layers arrive as a GPU image (LayerIntake's FillHidden pass)
// instead of Upload's CPU copy, so Upload, the MMPX pool and the PokeDaisy HUD texture are gone.

// Vulkan 3D Diorama renderer for 2D retro consoles (GB/GBC, GBA, DS 2D).
// Renders up to 8 extracted hardware RGBA8888 layers as concentric curved or flat 3D planes
// (plus 2.5D instanced thickness slices, luminance bas-relief, and extruded silhouette walls)
// directly inside AzaharVR's existing OpenXR projection layer pass (0 extra OpenXR layers).

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "common/diorama_layers.h"
#include "vr/diorama/diorama_vk.h"

namespace PSXR::VR::Vis {

/// 128-byte push-constant block (within Vulkan's guaranteed minimum across desktop & mobile GPUs).
struct DioramaPushConstants {
    std::array<float, 16> mvp{};    ///< proj * view * screen_pose (OpenGL clip space -> Vulkan)
    std::array<float, 4> shape{};   ///< x: half_w (m), y: half_h (m), z: curve_radius, w: cols
    std::array<float, 4> layer{};   ///< x: z_offset (m), y: array_layer, z: slice_dz, w: slices
    std::array<float, 4> volume{};  ///< x: volume_mode, y: relief_m, z: tex_scale, w: shader_strength
    std::array<float, 4> flags{};   ///< x: debug_tint, y: eye_index, z: depth_norm, w: highlight
};
static_assert(sizeof(DioramaPushConstants) == 128);

/// Vertex for extruded silhouette side-wall meshes (Phase 3 single-batch wall extrusion).
struct ExtrudedWallVertex {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
    float layer = 0.0f;
    float shade = 1.0f;
};

/// Computes how many mesh columns a diorama plane needs for smooth curvature (1 when flat).
constexpr uint32_t DioramaColumns(float curve_radius, bool high_detail = false) {
    if (high_detail) {
        return 48u;
    }
    return curve_radius > 0.0f ? 24u : 1u;
}

/// Computes how many mesh rows a diorama plane needs (1 for flat/slices/extruded, 32 for bas-relief).
constexpr uint32_t DioramaRows(Common::Diorama::VolumeMode mode) {
    return mode == Common::Diorama::VolumeMode::BasRelief ? 32u : 1u;
}

/// Computes GPU instance count for a layer (1 for flat/HUD/backdrop, 1 + slice_count for Slices,
/// 2 for Extruded back + front bulged caps).
constexpr uint32_t DioramaInstanceCount(const Common::Diorama::OwnedLayer& layer,
                                        const Common::Diorama::Config& cfg) {
    if (cfg.volume == Common::Diorama::VolumeMode::Extruded && !layer.is_backdrop && !layer.is_hud) {
        return 2u;
    }
    // Sprites only: a whole map in slices doubles every edge it has, to each eye
    if (cfg.volume != Common::Diorama::VolumeMode::Slices || !layer.is_sprite) {
        return 1u;
    }
    const uint32_t extra = cfg.slice_count > 8u ? 8u : cfg.slice_count;
    return 1u + (extra > 0u ? extra : 1u);
}

/// The size a layer `z_offset` metres from the screen (negative: behind) is drawn at, so from the
/// viewer `distance` metres away it fills the same frame as the screen.
constexpr float DioramaWindowScale(float z_offset, float distance) {
    if (!(distance > 0.05f)) {
        return 1.0f;
    }
    const float s = (distance - z_offset) / distance;
    return s < 0.25f ? 0.25f : s > 4.0f ? 4.0f : s;
}

/// True if a layer should be skipped when rendering (e.g. See-Through Sky skips the backdrop).
constexpr bool DioramaSkipLayer(const Common::Diorama::OwnedLayer& layer,
                                const Common::Diorama::Config& cfg) {
    return cfg.see_through_sky && layer.is_backdrop;
}

/// Shadows: the layers that cast onto layer `i` (bit j: layer j), the drawn ones in front of it
/// (smaller depth_norm), no backdrop or HUD; none onto a HUD layer.
inline uint32_t DioramaShadowCasters(const Common::Diorama::OwnedStack& stack, uint32_t count,
                                     uint32_t i, const Common::Diorama::Config& cfg) {
    if (cfg.shadow_mode == 0 || i >= count || stack.layers[i].is_hud ||
        DioramaSkipLayer(stack.layers[i], cfg)) {
        return 0;
    }
    uint32_t mask = 0;
    for (uint32_t j = 0; j < count && j < Common::Diorama::kMaxLayers; ++j) {
        const auto& c = stack.layers[j];
        if (j != i && !c.is_hud && !c.is_backdrop && !DioramaSkipLayer(c, cfg) &&
            c.depth_norm < stack.layers[i].depth_norm - 0.01f) {
            mask |= 1u << j;
        }
    }
    return mask;
}

/// pc.flags.x: debug tint bits 0-3, colour correction 4-6, shader 7-10, shadow casters 11-18,
/// shadow mode 19-20 (all below 2^24, exact in a float).
constexpr uint32_t PackDioramaFlags(uint32_t debug_tint, uint32_t color_correction,
                                    uint32_t shader_bits, uint32_t casters, uint32_t shadow_mode) {
    return (debug_tint & 15u) | ((color_correction & 7u) << 4) | ((shader_bits & 15u) << 7) |
           ((casters & 255u) << 11) | ((shadow_mode & 3u) << 19);
}

/// Builds single-batch silhouette extrusion side-wall quads (6 vertices per opaque-to-transparent
/// pixel boundary edge) for `layer` in screen local coordinates.
/// Pure CPU helper, unit-tested without Vulkan.
std::vector<ExtrudedWallVertex> BuildExtrudedWallVertices(
    const Common::Diorama::OwnedLayer& layer, uint32_t width, uint32_t height,
    float screen_width_m, float screen_height_m, float curve_radius, float z_front,
    float thickness_m, uint32_t array_layer, std::size_t max_quads = 16384);

/// PSXR: 3D Style Stereo Screen (Azahar's cores do it in the core): every layer on the screen,
/// moved this far sideways for this eye (by stack index); `stretch`: Edge Fill Stretch, the strip
/// a moved layer leaves at the screen's edge repeats the layer's edge column.
struct LayerShift {
    std::array<float, Common::Diorama::kMaxLayers> shift_m{};
    bool stretch = false;
    /// The screen's frame, in half widths: a moved layer ends there (Edge Fill Crop: under 1).
    float frame = 1.0f;
    /// Each layer this much nearer than the one before it (by index), so layers on one curved
    /// screen don't fight in depth: each is drawn as flat columns, and moved along the arc its
    /// columns no longer meet the other layers' (they sag up to 0.2 mm at 45 degrees).
    static constexpr float kStepM = 0.001f;
};

/// Vulkan GPU resources for 3D Diorama rendering inside a projection render pass.
/// PSXR: the render pass is DioramaHost's (the projection swapchain's colour + a depth image); the
/// layers are an sRGB view of LayerIntake's array, bound per slot with BindLayers.
class DioramaRenderer {
public:
    /// LayerIntake's slots (one descriptor set each).
    static constexpr uint32_t kSlots = 5;

    DioramaRenderer();
    ~DioramaRenderer();
    DioramaRenderer(const DioramaRenderer&) = delete;
    DioramaRenderer& operator=(const DioramaRenderer&) = delete;

    bool Init(const PSXR::VR::Diorama::Vk& vk, VkRenderPass render_pass,
              VkSampleCountFlagBits samples);
    void Destroy();
    bool Ready() const;

    /// The slot's layers (a 2D array view, sRGB), sampled nearest; `styled`:
    /// layer_shader.h's pictures of them (the same, sampled linear), null: none (the shader_id is 0 then).
    void BindLayers(uint32_t slot, VkImageView view, VkImageView styled = VK_NULL_HANDLE);

    /// Records back-to-front 3D diorama draw calls inside the active projection render pass.
    /// `slot`: the layers BindLayers gave; `tex_scale`: image pixels per console pixel (Azahar's
    /// uploaded_tex_scale: 2 after MMPX there; here the core's internal resolution).
    /// `shift` (PSXR, 3D Style Stereo Screen): each layer moved sideways on the screen; null:
    /// none (the Diorama).
    void Record(VkCommandBuffer cmd, const std::array<float, 16>& mvp, float screen_width_m,
                float screen_height_m, float curve_radius, float screen_distance_m, float ipd_m,
                int eye_index, const Common::Diorama::OwnedStack& stack,
                const Common::Diorama::Config& cfg, uint32_t slot, float tex_scale,
                const LayerShift* shift = nullptr) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace PSXR::VR::Vis
