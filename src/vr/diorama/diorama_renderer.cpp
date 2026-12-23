// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR diorama: Azahar VR src/frame_xr/vis/diorama_renderer.cpp (fix/super-res-stabilise
// db2951904). BuildExtrudedWallVertices and Record's maths are Azahar's, unchanged. Changed for
// PSXR: C Vulkan calls through Diorama::Vk instead of vulkan.hpp; shaders from diorama_spv.h; one
// descriptor set per LayerIntake slot instead of the uploaded texture (Upload, the MMPX pool and
// the PokeDaisy HUD texture and its draw are gone: PSXR's layers come in on the GPU, a HUD is one
// of them); tex_scale is the caller's; BindLayers takes a second view (layer_shader.h's
// pictures, diorama.frag's u_styled); Record takes a sideways shift per layer (3D Style Stereo
// Screen, which Azahar's cores do themselves).

#include "vr/diorama/diorama_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

#include "vr/diorama/diorama_spv.h"
#include "vr/log.h"

namespace PSXR::VR::Vis {

std::vector<ExtrudedWallVertex> BuildExtrudedWallVertices(
    const Common::Diorama::OwnedLayer& layer, uint32_t width, uint32_t height,
    float screen_width_m, float screen_height_m, float curve_radius, float z_front,
    float thickness_m, uint32_t array_layer, std::size_t max_quads) {
    std::vector<ExtrudedWallVertex> verts;
    if (width == 0 || height == 0 || thickness_m <= 0.0f ||
        layer.pixels.size() < static_cast<std::size_t>(width) * height) {
        return verts;
    }

    const auto is_opaque = [&](int x, int y) -> bool {
        if (x < 0 || y < 0 || x >= static_cast<int>(width) || y >= static_cast<int>(height)) {
            return false;
        }
        const uint32_t px =
            layer.pixels[static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)];
        return (px >> 24) >= 16u;
    };

    const float z_back = z_front - thickness_m;
    const float inv_w = 1.0f / static_cast<float>(width);
    const float inv_h = 1.0f / static_cast<float>(height);
    const float flayer = static_cast<float>(array_layer);
    const float half_w = screen_width_m * 0.5f;
    const float half_h = screen_height_m * 0.5f;
    const bool curved = curve_radius > 0.0f;
    const float r_front = curved ? std::max(0.05f, curve_radius - z_front) : 0.0f;
    const float r_back = curved ? std::max(0.05f, curve_radius - z_back) : 0.0f;

    // Precompute per-column X/Z for front and back planes (<= width+1 trig calls vs ~98k/frame).
    struct ColXZ {
        float fx, fz, bx, bz;
    };
    std::vector<ColXZ> cols(static_cast<std::size_t>(width) + 1);
    for (uint32_t x = 0; x <= width; ++x) {
        const float u = static_cast<float>(x) * inv_w * 2.0f - 1.0f;
        if (!curved) {
            const float px = u * half_w;
            cols[x] = {px, z_front, px, z_back};
        } else {
            const float phi = u * half_w / curve_radius;
            const float s = std::sin(phi);
            const float c = std::cos(phi);
            cols[x] = {r_front * s, curve_radius - r_front * c, r_back * s,
                       curve_radius - r_back * c};
        }
    }

    std::size_t quads = 0;
    const auto emit_wall = [&](uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, float sample_u,
                               float sample_v, float shade) {
        if (quads >= max_quads) {
            return;
        }
        const float py0 = ((1.0f - static_cast<float>(y0) * inv_h) * 2.0f - 1.0f) * half_h;
        const float py1 = ((1.0f - static_cast<float>(y1) * inv_h) * 2.0f - 1.0f) * half_h;
        const ColXZ& c0 = cols[x0];
        const ColXZ& c1 = cols[x1];

        const ExtrudedWallVertex vf0{c0.fx, py0, c0.fz, sample_u, sample_v, flayer, shade};
        const ExtrudedWallVertex vf1{c1.fx, py1, c1.fz, sample_u, sample_v, flayer, shade};
        const ExtrudedWallVertex vb0{c0.bx, py0, c0.bz, sample_u, sample_v, flayer, shade * 0.72f};
        const ExtrudedWallVertex vb1{c1.bx, py1, c1.bz, sample_u, sample_v, flayer, shade * 0.72f};
        verts.push_back(vf0);
        verts.push_back(vb0);
        verts.push_back(vb1);
        verts.push_back(vf0);
        verts.push_back(vb1);
        verts.push_back(vf1);
        ++quads;
    };

    for (uint32_t y = 0; y < height && quads < max_quads; ++y) {
        const float sample_v = (static_cast<float>(y) + 0.5f) * inv_h;
        for (uint32_t x = 0; x < width && quads < max_quads; ++x) {
            if (!is_opaque(static_cast<int>(x), static_cast<int>(y))) {
                continue;
            }
            const float sample_u = (static_cast<float>(x) + 0.5f) * inv_w;
            const int ix = static_cast<int>(x);
            const int iy = static_cast<int>(y);

            if (!is_opaque(ix - 1, iy)) {
                emit_wall(x, y, x, y + 1, sample_u, sample_v, 0.82f);
            }
            if (!is_opaque(ix + 1, iy)) {
                emit_wall(x + 1, y + 1, x + 1, y, sample_u, sample_v, 0.88f);
            }
            if (!is_opaque(ix, iy - 1)) {
                emit_wall(x + 1, y, x, y, sample_u, sample_v, 0.94f);
            }
            if (!is_opaque(ix, iy + 1)) {
                emit_wall(x, y + 1, x + 1, y + 1, sample_u, sample_v, 0.76f);
            }
        }
    }
    return verts;
}

struct DioramaRenderer::Impl {
    const PSXR::VR::Diorama::Vk* vk = nullptr;
    VkRenderPass render_pass = VK_NULL_HANDLE;

    VkSampler nearest_sampler = VK_NULL_HANDLE; ///< crisp pixel-art sampling (no alpha-bleed halos)
    VkSampler linear_sampler = VK_NULL_HANDLE;  ///< PSXR: layer_shader.h's pictures
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kSlots> sets{};
    std::array<bool, kSlots> bound{};
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline wall_pipeline = VK_NULL_HANDLE; ///< solid extruded silhouette side-wall pipeline
    VkPipeline strip_pipeline = VK_NULL_HANDLE; ///< PSXR: Edge Fill Stretch (edge_strip.vert)

    /// Reusable host-visible vertex buffer for VolumeMode::Extruded side walls.
    static constexpr std::size_t kMaxWallQuads = 24576;
    static constexpr std::size_t kMaxWallVerts = kMaxWallQuads * 6;
    VkBuffer wall_vb = VK_NULL_HANDLE;
    VkDeviceMemory wall_vb_mem = VK_NULL_HANDLE;
    void* wall_vb_mapped = nullptr;
    struct WallCacheKey {
        uint64_t serial = 0;
        float width = 0.0f;
        float height = 0.0f;
        float curve = 0.0f;
        float dist = 0.0f;
        float span = 0.0f;
        float thickness = 0.0f;
        bool invert = false;
        bool see_through = false;
        std::array<float, Common::Diorama::kMaxLayers> layer_depth_bias{};
        bool operator==(const WallCacheKey&) const = default;
    };
    WallCacheKey wall_key{};
    std::array<std::pair<uint32_t, uint32_t>, Common::Diorama::kMaxLayers> wall_ranges{};
    bool ready = false;
};

DioramaRenderer::DioramaRenderer() : impl(std::make_unique<Impl>()) {}

DioramaRenderer::~DioramaRenderer() {
    Destroy();
}

bool DioramaRenderer::Init(const PSXR::VR::Diorama::Vk& vk, VkRenderPass render_pass,
                           VkSampleCountFlagBits samples) {
    Destroy();
    impl->vk = &vk;
    impl->render_pass = render_pass;
    const VkDevice device = vk.device;

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_NEAREST;
    sci.minFilter = VK_FILTER_NEAREST;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 0.0f;
    if (vk.vkCreateSampler(device, &sci, nullptr, &impl->nearest_sampler) != VK_SUCCESS) {
        Destroy();
        return false;
    }

    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    if (vk.vkCreateSampler(device, &sci, nullptr, &impl->linear_sampler) != VK_SUCCESS) {
        Destroy();
        return false;
    }

    VkDescriptorSetLayoutBinding binding[2]{};
    binding[0].binding = 0;
    binding[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding[0].descriptorCount = 1;
    binding[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    binding[1] = binding[0];
    binding[1].binding = 1;
    binding[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo dlci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dlci.bindingCount = 2;
    dlci.pBindings = binding;
    if (vk.vkCreateDescriptorSetLayout(device, &dlci, nullptr, &impl->set_layout) != VK_SUCCESS) {
        Destroy();
        return false;
    }
    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kSlots};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = kSlots;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &pool_size;
    if (vk.vkCreateDescriptorPool(device, &dpci, nullptr, &impl->desc_pool) != VK_SUCCESS) {
        Destroy();
        return false;
    }
    std::array<VkDescriptorSetLayout, kSlots> layouts;
    layouts.fill(impl->set_layout);
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = impl->desc_pool;
    dsai.descriptorSetCount = kSlots;
    dsai.pSetLayouts = layouts.data();
    if (vk.vkAllocateDescriptorSets(device, &dsai, impl->sets.data()) != VK_SUCCESS) {
        Destroy();
        return false;
    }

    VkPushConstantRange pc_range{};
    pc_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pc_range.size = sizeof(DioramaPushConstants);
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &impl->set_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pc_range;
    if (vk.vkCreatePipelineLayout(device, &plci, nullptr, &impl->pipeline_layout) != VK_SUCCESS) {
        Destroy();
        return false;
    }

    namespace Spv = PSXR::VR::Diorama::Spv;
    const VkShaderModule vert = vk.Module(Spv::kDioramaVert, sizeof(Spv::kDioramaVert));
    const VkShaderModule wall_vert =
        vk.Module(Spv::kExtrudedWallVert, sizeof(Spv::kExtrudedWallVert));
    const VkShaderModule frag = vk.Module(Spv::kDioramaFrag, sizeof(Spv::kDioramaFrag));
    const VkShaderModule strip_vert = vk.Module(Spv::kEdgeStripVert, sizeof(Spv::kEdgeStripVert));
    const auto drop_modules = [&] {
        for (VkShaderModule m : {vert, wall_vert, frag, strip_vert}) {
            if (m) {
                vk.vkDestroyShaderModule(device, m, nullptr);
            }
        }
    };
    if (!vert || !wall_vert || !frag || !strip_vert) {
        drop_modules();
        Destroy();
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    for (auto& s : stages) {
        s.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        s.pName = "main";
    }
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = samples;
    VkPipelineDepthStencilStateCreateInfo ds{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState blend_att{};
    blend_att.blendEnable = VK_TRUE;
    blend_att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_att.colorBlendOp = VK_BLEND_OP_ADD;
    blend_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_att.alphaBlendOp = VK_BLEND_OP_ADD;
    blend_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &blend_att;
    const VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dyn_states;

    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = 2;
    gp.pStages = stages;
    gp.pVertexInputState = &vi;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &dyn;
    gp.layout = impl->pipeline_layout;
    gp.renderPass = render_pass;
    const VkResult res =
        vk.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, nullptr, &impl->pipeline);

    VkPipelineShaderStageCreateInfo wall_stages[2] = {stages[0], stages[1]};
    wall_stages[0].module = wall_vert;
    VkVertexInputBindingDescription wall_binding{0, sizeof(ExtrudedWallVertex),
                                                 VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription wall_attrs[3] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ExtrudedWallVertex, x)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ExtrudedWallVertex, u)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ExtrudedWallVertex, layer)},
    };
    VkPipelineVertexInputStateCreateInfo wall_vi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    wall_vi.vertexBindingDescriptionCount = 1;
    wall_vi.pVertexBindingDescriptions = &wall_binding;
    wall_vi.vertexAttributeDescriptionCount = 3;
    wall_vi.pVertexAttributeDescriptions = wall_attrs;
    gp.pStages = wall_stages;
    gp.pVertexInputState = &wall_vi;
    const VkResult wall_res =
        vk.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, nullptr, &impl->wall_pipeline);
    VkPipelineShaderStageCreateInfo strip_stages[2] = {stages[0], stages[1]};
    strip_stages[0].module = strip_vert;
    gp.pStages = strip_stages;
    gp.pVertexInputState = &vi;
    const VkResult strip_res =
        vk.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, nullptr, &impl->strip_pipeline);
    drop_modules();
    if (res != VK_SUCCESS || wall_res != VK_SUCCESS || strip_res != VK_SUCCESS) {
        Destroy();
        return false;
    }

    const VkDeviceSize wall_bytes =
        static_cast<VkDeviceSize>(Impl::kMaxWallVerts) * sizeof(ExtrudedWallVertex);
    if (!vk.MakeBuffer(wall_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       &impl->wall_vb, &impl->wall_vb_mem, &impl->wall_vb_mapped)) {
        Destroy();
        return false;
    }
    impl->ready = true;
    return true;
}

void DioramaRenderer::Destroy() {
    if (!impl || !impl->vk) {
        return;
    }
    const auto& vk = *impl->vk;
    const VkDevice d = vk.device;
    vk.FreeBuffer(&impl->wall_vb, &impl->wall_vb_mem, &impl->wall_vb_mapped);
    if (impl->wall_pipeline) {
        vk.vkDestroyPipeline(d, impl->wall_pipeline, nullptr);
    }
    if (impl->strip_pipeline) {
        vk.vkDestroyPipeline(d, impl->strip_pipeline, nullptr);
    }
    if (impl->pipeline) {
        vk.vkDestroyPipeline(d, impl->pipeline, nullptr);
    }
    if (impl->pipeline_layout) {
        vk.vkDestroyPipelineLayout(d, impl->pipeline_layout, nullptr);
    }
    if (impl->desc_pool) {
        vk.vkDestroyDescriptorPool(d, impl->desc_pool, nullptr);
    }
    if (impl->set_layout) {
        vk.vkDestroyDescriptorSetLayout(d, impl->set_layout, nullptr);
    }
    if (impl->nearest_sampler) {
        vk.vkDestroySampler(d, impl->nearest_sampler, nullptr);
    }
    if (impl->linear_sampler) {
        vk.vkDestroySampler(d, impl->linear_sampler, nullptr);
    }
    impl = std::make_unique<Impl>();
}

bool DioramaRenderer::Ready() const {
    return impl->ready;
}

void DioramaRenderer::BindLayers(uint32_t slot, VkImageView view, VkImageView styled) {
    if (!impl->ready || slot >= kSlots || !view) {
        return;
    }
    // No shaded pictures: the binding still needs a view, the shader doesn't read it.
    const VkDescriptorImageInfo info[2] = {
        {impl->nearest_sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {impl->linear_sampler, styled ? styled : view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet w[2]{};
    for (uint32_t i = 0; i < 2; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = impl->sets[slot];
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[i].pImageInfo = &info[i];
    }
    impl->vk->vkUpdateDescriptorSets(impl->vk->device, 2, w, 0, nullptr);
    impl->bound[slot] = true;
    impl->wall_key = {}; // a new image: the walls are built again
}

void DioramaRenderer::Record(VkCommandBuffer cmd, const std::array<float, 16>& mvp,
                             float screen_width_m, float screen_height_m, float curve_radius,
                             float screen_distance_m, float ipd_m, int eye_index,
                             const Common::Diorama::OwnedStack& stack,
                             const Common::Diorama::Config& cfg, uint32_t slot,
                             float tex_scale, const LayerShift* shift) const {
    if (!impl->ready || slot >= kSlots || !impl->bound[slot] || !stack.Valid()) {
        return;
    }
    const auto& vk = *impl->vk;
    const float span_m =
        Common::Diorama::ComputeSpanMeters(cfg.depth_level, screen_width_m, screen_distance_m, ipd_m);
    const uint32_t layer_count =
        std::min<uint32_t>(stack.count, static_cast<uint32_t>(Common::Diorama::kMaxLayers));
    const bool is_extruded_mode = cfg.volume == Common::Diorama::VolumeMode::Extruded;
    const float extrude_thickness =
        std::clamp(std::max(cfg.slice_thickness_m, span_m * 0.08f), 0.012f, 0.045f);
    if (is_extruded_mode && impl->wall_vb_mapped) {
        const Impl::WallCacheKey key{stack.serial,    screen_width_m,    screen_height_m,
                                     curve_radius,    screen_distance_m, span_m,
                                     extrude_thickness, cfg.invert_depth, cfg.see_through_sky,
                                     cfg.layer_depth_bias};
        if (!(impl->wall_key == key)) {
            impl->wall_key = key;
            impl->wall_ranges.fill({0u, 0u});
            auto* dst = static_cast<ExtrudedWallVertex*>(impl->wall_vb_mapped);
            std::size_t cursor = 0;
            for (uint32_t i = 0; i < layer_count; ++i) {
                const auto& l = stack.layers[i];
                if (DioramaSkipLayer(l, cfg) || l.is_backdrop || l.is_hud) {
                    continue;
                }
                const std::size_t remaining_quads = (Impl::kMaxWallVerts - cursor) / 6;
                if (remaining_quads == 0) {
                    break;
                }
                const float z_off = Common::Diorama::LayerZOffsetMeters(l, cfg, span_m);
                const float window = DioramaWindowScale(z_off, screen_distance_m);
                const float layer_w = screen_width_m * (curve_radius > 0.0f ? 1.0f : window);
                const float layer_h = screen_height_m * window;
                const auto verts = BuildExtrudedWallVertices(
                    l, stack.width, stack.height, layer_w, layer_h, curve_radius, z_off,
                    extrude_thickness, i, remaining_quads);
                if (!verts.empty()) {
                    std::memcpy(dst + cursor, verts.data(),
                                verts.size() * sizeof(ExtrudedWallVertex));
                    impl->wall_ranges[i] = {static_cast<uint32_t>(cursor),
                                            static_cast<uint32_t>(verts.size())};
                    cursor += verts.size();
                }
            }
        }
    }
    const VkDescriptorSet set = impl->sets[slot];
    const VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl->pipeline);
    vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl->pipeline_layout, 0, 1,
                               &set, 0, nullptr);
    for (uint32_t i = 0; i < layer_count; ++i) {
        const auto& l = stack.layers[i];
        if (DioramaSkipLayer(l, cfg)) {
            continue;
        }
        const float z_off = Common::Diorama::LayerZOffsetMeters(l, cfg, span_m) +
                            (shift ? LayerShift::kStepM * static_cast<float>(i) : 0.0f); // PSXR
        const bool is_relief =
            cfg.volume == Common::Diorama::VolumeMode::BasRelief && !l.is_backdrop && !l.is_hud;
        const bool is_extruded = is_extruded_mode && !l.is_backdrop && !l.is_hud;
        const bool high_detail = is_relief;
        const uint32_t cols = DioramaColumns(curve_radius, high_detail);
        const uint32_t rows = high_detail ? DioramaRows(cfg.volume) : 1u;
        const uint32_t instances = DioramaInstanceCount(l, cfg);
        // A window box: each layer scaled by its distance so, seen from the middle, every layer
        // fills the screen's frame exactly (back layers had shrunk inside it, their edges showing).
        // A curved screen's arc is already one angle at every layer; only its height scales.
        const float window = DioramaWindowScale(z_off, screen_distance_m);
        DioramaPushConstants pc{};
        pc.mvp = mvp;
        if (shift && shift->shift_m[i] != 0.0f) {
            const float x = shift->shift_m[i];
            if (curve_radius > 0.0f) {
                // PSXR: along a curved screen's arc: mvp * T(0,0,R) * RotY(-x/R) * T(0,0,-R)
                // (CurvedDioramaPoint's angle phi becomes phi + x/R).
                const float a = -x / curve_radius;
                const float c = std::cos(a), s = std::sin(a), R = curve_radius;
                const std::array<float, 16> m{c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0,
                                              -R * s, 0, R - R * c, 1};
                for (int col = 0; col < 4; col++) {
                    for (int row = 0; row < 4; row++) {
                        float sum = 0.0f;
                        for (int k = 0; k < 4; k++) {
                            sum += mvp[k * 4 + row] * m[col * 4 + k];
                        }
                        pc.mvp[col * 4 + row] = sum;
                    }
                }
            } else {
                // PSXR: mvp * translate(x): the screen's x axis is the model's first column.
                for (int r = 0; r < 4; r++) {
                    pc.mvp[12 + r] += x * mvp[r];
                }
            }
        }
        pc.shape = {screen_width_m * 0.5f * (curve_radius > 0.0f ? 1.0f : window),
                    screen_height_m * 0.5f * window, curve_radius,
                    static_cast<float>(cols | (rows << 16))};
        const float slice_dz =
            is_extruded
                ? extrude_thickness
                : (instances > 1
                       ? std::clamp(std::max(cfg.slice_thickness_m, span_m * 0.08f), 0.015f, 0.055f)
                       : 0.0f);
        pc.layer = {z_off, static_cast<float>(i), slice_dz, static_cast<float>(instances)};
        const float vol_mode = is_extruded ? 3.0f : (is_relief ? 2.0f : static_cast<float>(cfg.volume));
        const float relief_scaled = std::clamp(span_m * 0.025f, 0.004f, 0.012f);
        const float vol_relief = is_relief ? relief_scaled : 0.0f;
        pc.volume = {vol_mode, vol_relief, tex_scale, cfg.shader_strength};
        const uint32_t sh_bits = (!l.is_hud && cfg.shader_id <= 8u) ? cfg.shader_id : 0u;
        const uint32_t casters = DioramaShadowCasters(stack, layer_count, i, cfg);
        const uint32_t flags_packed =
            PackDioramaFlags(static_cast<uint32_t>(cfg.debug_tint), cfg.color_correction,
                             sh_bits, casters, casters != 0 ? cfg.shadow_mode : 0u);
        pc.flags = {static_cast<float>(flags_packed), static_cast<float>(eye_index),
                    l.depth_norm, 0.0f};
        const float layer_width_m = screen_width_m * (curve_radius > 0.0f ? 1.0f : window);
        const float moved_u = shift && layer_width_m > 0.0f ? 2.0f * shift->shift_m[i] / layer_width_m : 0.0f;
        if (shift) {
            // PSXR: a moved layer ends at the screen's own edges. Cut here and not by a scissor, which is
            // upright in the eye image: with the head tilted it cut a corner off the side.
            pc.volume[0] = 4.0f;
            pc.layer[2] = std::clamp(-shift->frame - moved_u, -1.0f, 1.0f);
            pc.volume[1] = std::clamp(shift->frame - moved_u, -1.0f, 1.0f);
        }
        // Draw extruded voxel silhouette side walls first so front/back caps close cleanly over them
        if (is_extruded && impl->wall_pipeline && impl->wall_ranges[i].second > 0) {
            const VkDeviceSize vb_off = 0;
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl->wall_pipeline);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl->pipeline_layout,
                                       0, 1, &set, 0, nullptr);
            vk.vkCmdBindVertexBuffers(cmd, 0, 1, &impl->wall_vb, &vb_off);
            vk.vkCmdPushConstants(cmd, impl->pipeline_layout, stages, 0, sizeof(pc), &pc);
            vk.vkCmdDraw(cmd, impl->wall_ranges[i].second, 1, impl->wall_ranges[i].first, 0);
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl->pipeline);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl->pipeline_layout,
                                       0, 1, &set, 0, nullptr);
        }
        vk.vkCmdPushConstants(cmd, impl->pipeline_layout, stages, 0, sizeof(pc), &pc);
        vk.vkCmdDraw(cmd, cols * rows * 6u, instances, 0, 0);
        // PSXR: Edge Fill Stretch. The layer moved right leaves a strip at the screen's left
        // edge (and left: at the right one), which repeats its edge column.
        if (shift && shift->stretch && impl->strip_pipeline && moved_u != 0.0f) {
            DioramaPushConstants sp = pc;
            sp.shape[3] = 0.0f; // the layer's own size, so the two meet
            sp.volume[1] = z_off; // edge_strip.vert: the layer's own depth
            sp.layer = moved_u > 0.0f ? std::array<float, 4>{-1.0f - moved_u, -1.0f, static_cast<float>(i), 0.0f}
                                    : std::array<float, 4>{1.0f, 1.0f - moved_u, static_cast<float>(i), 1.0f};
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl->strip_pipeline);
            vk.vkCmdPushConstants(cmd, impl->pipeline_layout, stages, 0, sizeof(sp), &sp);
            vk.vkCmdDraw(cmd, 6, 1, 0, 0);
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl->pipeline);
        }
    }
}

} // namespace PSXR::VR::Vis
