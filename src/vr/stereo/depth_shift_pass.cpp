// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR host3d: Z-Buffer 3D on the host (depth_shift_pass.h), from Azahar VR's vk_depth_shift.cpp
// (db2951904): the same passes and numbers (BasePush, Make), over plain Vulkan instead of Azahar's
// scheduler.

#include "vr/stereo/depth_shift_pass.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "vr/dynamic_res.h"
#include "vr/log.h"
#include "vr/stereo/depth_shift_spv.h"

namespace PSXR::VR {

namespace DS = DepthShift;

#define PSXR_VR_DEPTH_FNS(X)                                                                       \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout)                          \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout)           \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets)               \
    X(vkUpdateDescriptorSets) X(vkCreateShaderModule) X(vkDestroyShaderModule)                     \
    X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateFramebuffer) X(vkDestroyFramebuffer)      \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory)         \
    X(vkFreeMemory) X(vkBindImageMemory)                                                           \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers)                     \
    X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence)         \
    X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkQueueSubmit)                         \
    X(vkCmdPipelineBarrier) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline)     \
    X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor)        \
    X(vkCmdDraw)                                                                                   \
    X(vkCreateQueryPool) X(vkDestroyQueryPool) X(vkGetQueryPoolResults) X(vkCmdResetQueryPool)     \
    X(vkCmdWriteTimestamp)

struct DepthShiftPass::Fns {
#define PSXR_VR_DECLARE(name) PFN_##name name = nullptr;
    PSXR_VR_DEPTH_FNS(PSXR_VR_DECLARE)
#undef PSXR_VR_DECLARE
};

namespace {

constexpr VkFormat kMapFormat = VK_FORMAT_R16G16_SFLOAT; ///< colour attachment everywhere
/// How far an edge's nearer side spreads over the farther one in the shift map, in the console's
/// own pixels (Azahar's EdgeSpread default).
constexpr float kEdgeSpread = 2.0f;

bool ReadInPlace(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_GENERAL ||
           layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ||
           layout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
}

bool IsDepthFormat(VkFormat f) {
    switch (f) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}

/// PSXR_DEPTH_SHIFT_VIEW=1 (development): the eyes show the shift the pass reads.
bool ShowShift() {
    static const bool on = [] {
        const char* v = std::getenv("PSXR_DEPTH_SHIFT_VIEW");
        return v && v[0] == '1';
    }();
    return on;
}

} // namespace

DepthShiftPush DepthShiftPushFor(const PixelRect& rect, bool reversed, bool linear,
                                 bool clear_is_layer, const ZBufferSettings& s, int eye, float holo,
                                 float max_shift) {
    const float w = static_cast<float>(rect.width);
    const float h = static_cast<float>(rect.height);
    const float x0 = static_cast<float>(rect.x);
    const float y0 = static_cast<float>(rect.y);
    const float x1 = x0 + w;
    const float y1 = y0 + h;
    // `strength` eases the whole shift in and out (Runtime::SubmitFrame); 1: as the rows say.
    const float strength = std::clamp(s.strength, 0.0f, 1.0f);
    float shift_px =
        strength * DS::ShiftPixels(static_cast<uint32_t>(std::clamp(s.depth_pct, 0, 100)), w);
    float conv_px = strength * DS::ConvergenceOffset(s.convergence, w, true);
    // layer_depth.h: the eyes' pictures of a far point never farther apart than the eyes.
    const float far_apart = 2.0f * shift_px + 2.0f * std::max(conv_px, 0.0f);
    const float limit = std::max(max_shift, 0.0f) * w;
    if (far_apart > limit && far_apart > 0.0f) {
        const float k = limit / far_apart;
        shift_px *= k;
        conv_px *= k;
    }
    const float clear = reversed ? 0.0f : 1.0f;
    // The console's pixel at this size (Azahar's max(src) / 400 for the 3DS's 400 pixels): PS1, PS2
    // and PSP pictures are 224 to 480 lines at 1x; PSP's 272 is the reference.
    const float px = std::max(1.0f, h / 272.0f);
    DepthShiftPush p{};
    p.src[0] = x1;
    p.src[1] = y1;
    p.src[2] = clear;
    p.src[3] = reversed ? 1.0f : 0.0f;
    // BasePush's middle: 35..65% each way.
    p.conv[0] = x0 + 0.35f * w;
    p.conv[1] = y0 + 0.35f * h;
    p.conv[2] = x0 + 0.65f * w;
    p.conv[3] = y0 + 0.65f * h;
    p.extra[0] = DS::kSkyBand;
    p.extra[1] = DS::kNearLimit;
    p.extra[2] = ShowShift() ? 1.0f : 0.0f;
    p.extra[3] = std::max(s.convergence_depth, 0.0f); // 0: the map pass works the convergence out
    p.layer[1] = clear_is_layer ? 1.0f : 0.0f;
    p.layer[3] = linear ? 1.0f : 0.0f;
    p.more[0] = px;
    p.more[1] = x0;
    p.more[2] = y0;
    if (eye < 0) {
        // The shift map: at the picture's own pixels.
        p.map[1] = 1.0f;
        p.map[3] = 1.0f;
        p.shift[0] = kEdgeSpread * px;
        p.shift[2] = x0 + 0.5f;
        p.shift[3] = x1 - 0.5f;
        return p;
    }
    const bool right = eye == 1;
    // The eyes side by side: the right one's output pixels start at x = w.
    p.map[0] = x0 - (right ? w : 0.0f);
    p.map[1] = 1.0f;
    p.map[2] = y0;
    p.map[3] = 1.0f;
    const float side = DS::EyeFactor(right, s.dominant);
    // Window Parallax: the head's sideways move moves both eyes (half eye distances).
    const float holo_eye = s.parallax ? std::clamp(holo, -1.0f, 1.0f) : 0.0f;
    p.shift[0] = (side + holo_eye) * shift_px;
    p.shift[1] = 0.0f;
    p.shift[2] = x0 + 0.5f;
    p.shift[3] = x1 - 0.5f;
    // HUD Depth: the layers' shift for this eye, in the picture's pixels.
    const float hud_ndc = DS::HudDepthShiftNdc(s.hud_depth, true);
    p.layer[2] = strength * side * hud_ndc * 0.5f * w;
    // Convergence: the whole eye's picture moves (the right eye's right for a positive value).
    p.more[3] = side * conv_px;
    return p;
}

DepthShiftPass::~DepthShiftPass() {
    Shutdown();
}

bool DepthShiftPass::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
                          VkDevice device_, uint32_t queue_family_, VkQueue queue_,
                          QueueLock* queue_lock_) {
    device = device_;
    queue = queue_;
    queue_family = queue_family_;
    queue_lock = queue_lock_;
    vk = new Fns;
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    auto gmp = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(instance, "vkGetPhysicalDeviceMemoryProperties"));
    bool ok = gdpa != nullptr && gmp != nullptr;
#define PSXR_VR_LOAD(name)                                                                         \
    vk->name = reinterpret_cast<PFN_##name>(gdpa ? gdpa(device, #name) : nullptr);                 \
    if (!vk->name) {                                                                               \
        VR_LOG_ERROR("Z-Buffer 3D: no " #name);                                                    \
        ok = false;                                                                                \
    }
    PSXR_VR_DEPTH_FNS(PSXR_VR_LOAD)
#undef PSXR_VR_LOAD
    if (!ok) {
        return false;
    }
    gmp(gpu, &memory_properties);
    const auto get_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        gipa(instance, "vkGetPhysicalDeviceProperties"));
    const auto get_queues = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
        gipa(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
    if (get_props && get_queues) {
        VkPhysicalDeviceProperties props{};
        get_props(gpu, &props);
        uint32_t n = 0;
        get_queues(gpu, &n, nullptr);
        std::vector<VkQueueFamilyProperties> families(n);
        get_queues(gpu, &n, families.data());
        VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        q.queryType = VK_QUERY_TYPE_TIMESTAMP;
        q.queryCount = 2;
        if (queue_family < n && families[queue_family].timestampValidBits > 0 &&
            vk->vkCreateQueryPool(device, &q, nullptr, &timestamps) == VK_SUCCESS) {
            timestamp_period = props.limits.timestampPeriod;
        }
    }

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    ok &= vk->vkCreateSampler(device, &sci, nullptr, &linear) == VK_SUCCESS;
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    ok &= vk->vkCreateSampler(device, &sci, nullptr, &nearest) == VK_SUCCESS;

    VkDescriptorSetLayoutBinding bindings[2]{};
    for (uint32_t i = 0; i < 2; i++) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 2;
    dslci.pBindings = bindings;
    ok &= vk->vkCreateDescriptorSetLayout(device, &dslci, nullptr, &set_layout) == VK_SUCCESS;

    VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DepthShiftPush)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &set_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &range;
    ok &= vk->vkCreatePipelineLayout(device, &plci, nullptr, &pipeline_layout) == VK_SUCCESS;

    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 2;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &size;
    ok &= vk->vkCreateDescriptorPool(device, &dpci, nullptr, &pool) == VK_SUCCESS;
    if (ok) {
        const VkDescriptorSetLayout layouts[2] = {set_layout, set_layout};
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 2;
        dsai.pSetLayouts = layouts;
        VkDescriptorSet sets[2] = {};
        ok &= vk->vkAllocateDescriptorSets(device, &dsai, sets) == VK_SUCCESS;
        map_set = sets[0];
        eye_set = sets[1];
    }

    const auto module = [&](const uint32_t* code, size_t bytes, VkShaderModule* out) {
        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smci.codeSize = bytes;
        smci.pCode = code;
        return vk->vkCreateShaderModule(device, &smci, nullptr, out) == VK_SUCCESS;
    };
    ok &= module(Shaders::kDepthShiftVert, sizeof(Shaders::kDepthShiftVert), &vert);
    ok &= module(Shaders::kDepthShiftMapFrag, sizeof(Shaders::kDepthShiftMapFrag), &map_frag);
    ok &= module(Shaders::kDepthShiftEyeFrag, sizeof(Shaders::kDepthShiftEyeFrag), &eye_frag);

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = queue_family;
    ok &= vk->vkCreateCommandPool(device, &cpci, nullptr, &command_pool) == VK_SUCCESS;
    if (ok) {
        VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cbai.commandPool = command_pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        ok &= vk->vkAllocateCommandBuffers(device, &cbai, &cmd) == VK_SUCCESS;
    }
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    ok &= vk->vkCreateFence(device, &fci, nullptr, &fence) == VK_SUCCESS;
    if (!ok) {
        VR_LOG_ERROR("Z-Buffer 3D: the passes could not be made");
    }
    return ok;
}

void DepthShiftPass::Shutdown() {
    if (!vk) {
        return;
    }
    if (device) {
        Idle();
        FreeImage(shift_map);
        FreeImage(eyes);
        for (auto& [key, p] : pipelines) {
            vk->vkDestroyPipeline(device, p, nullptr);
        }
        pipelines.clear();
        for (auto& [format, rp] : render_passes) {
            vk->vkDestroyRenderPass(device, rp, nullptr);
        }
        render_passes.clear();
        vk->vkDestroyFence(device, fence, nullptr);
        vk->vkDestroyQueryPool(device, timestamps, nullptr);
        timestamps = VK_NULL_HANDLE;
        timestamp_period = 0.0f;
        vk->vkDestroyCommandPool(device, command_pool, nullptr);
        vk->vkDestroyShaderModule(device, vert, nullptr);
        vk->vkDestroyShaderModule(device, map_frag, nullptr);
        vk->vkDestroyShaderModule(device, eye_frag, nullptr);
        vk->vkDestroyDescriptorPool(device, pool, nullptr);
        vk->vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
        vk->vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
        vk->vkDestroySampler(device, linear, nullptr);
        vk->vkDestroySampler(device, nearest, nullptr);
    }
    delete vk;
    vk = nullptr;
    device = VK_NULL_HANDLE;
}

VkRenderPass DepthShiftPass::RenderPassFor(VkFormat format) {
    if (auto it = render_passes.find(format); it != render_passes.end()) {
        return it->second;
    }
    VkAttachmentDescription att{};
    att.format = format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; // written whole each frame
    att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    // Before: the last frame's readers of this image (the screen pass, the eye pass) are done.
    // After: the writes are seen by the next pass's and the screen pass's fragment reads.
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    rpci.dependencyCount = 2;
    rpci.pDependencies = deps;
    VkRenderPass rp = VK_NULL_HANDLE;
    if (vk->vkCreateRenderPass(device, &rpci, nullptr, &rp) != VK_SUCCESS) {
        VR_LOG_ERROR("Z-Buffer 3D: vkCreateRenderPass failed for format %d",
                     static_cast<int>(format));
        return VK_NULL_HANDLE;
    }
    render_passes[format] = rp;
    return rp;
}

VkPipeline DepthShiftPass::PipelineFor(VkFormat format, VkShaderModule fragment) {
    const auto key = std::make_pair(format, fragment);
    if (auto it = pipelines.find(key); it != pipelines.end()) {
        return it->second;
    }
    const VkRenderPass rp = RenderPassFor(format);
    if (!rp) {
        return VK_NULL_HANDLE;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    stages[1].pName = "main";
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
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &blend;
    const VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dyn_states;
    VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dyn;
    gpci.layout = pipeline_layout;
    gpci.renderPass = rp;
    VkPipeline p = VK_NULL_HANDLE;
    if (vk->vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpci, nullptr, &p) !=
        VK_SUCCESS) {
        VR_LOG_ERROR("Z-Buffer 3D: vkCreateGraphicsPipelines failed");
        return VK_NULL_HANDLE;
    }
    pipelines[key] = p;
    return p;
}

bool DepthShiftPass::MakeImage(Image& image, VkFormat format, uint32_t width, uint32_t height,
                               VkRenderPass render_pass) {
    FreeImage(image);
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vk->vkCreateImage(device, &ici, nullptr, &image.image) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vk->vkGetImageMemoryRequirements(device, image.image, &req);
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (memory_properties.memoryTypes[i].propertyFlags &
             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            type = i;
            break;
        }
    }
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    if (type == UINT32_MAX ||
        vk->vkAllocateMemory(device, &mai, nullptr, &image.memory) != VK_SUCCESS) {
        FreeImage(image);
        return false;
    }
    vk->vkBindImageMemory(device, image.image, image.memory, 0);
    VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivci.image = image.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = format;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vk->vkCreateImageView(device, &ivci, nullptr, &image.view) != VK_SUCCESS) {
        FreeImage(image);
        return false;
    }
    VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbci.renderPass = render_pass;
    fbci.attachmentCount = 1;
    fbci.pAttachments = &image.view;
    fbci.width = width;
    fbci.height = height;
    fbci.layers = 1;
    if (vk->vkCreateFramebuffer(device, &fbci, nullptr, &image.framebuffer) != VK_SUCCESS) {
        FreeImage(image);
        return false;
    }
    image.format = format;
    image.width = width;
    image.height = height;
    return true;
}

void DepthShiftPass::FreeImage(Image& image) {
    if (image.framebuffer) {
        vk->vkDestroyFramebuffer(device, image.framebuffer, nullptr);
    }
    if (image.view) {
        vk->vkDestroyImageView(device, image.view, nullptr);
    }
    if (image.image) {
        vk->vkDestroyImage(device, image.image, nullptr);
    }
    if (image.memory) {
        vk->vkFreeMemory(device, image.memory, nullptr);
    }
    image = {};
}

VkImageView DepthShiftPass::ViewOf(const ScreenImage& image, bool depth_aspect) {
    if (image.view) {
        return image.view;
    }
    VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivci.image = image.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = image.format;
    ivci.subresourceRange = {static_cast<VkImageAspectFlags>(depth_aspect ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                          : VK_IMAGE_ASPECT_COLOR_BIT),
                             0, 1, image.layer, 1};
    VkImageView view = VK_NULL_HANDLE;
    if (vk->vkCreateImageView(device, &ivci, nullptr, &view) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    frame_views.push_back(view);
    return view;
}

void DepthShiftPass::Forget() {
    Idle();
    map_valid = false;
}

bool DepthShiftPass::CanReuseMap(const CoreFrame& frame) const {
    const PixelRect rect = frame.RectOf(Eye::Left);
    return map_valid && !frame.stereo && !rect.Empty() &&
           shift_map.width == static_cast<uint32_t>(rect.x) + rect.width &&
           shift_map.height == static_cast<uint32_t>(rect.y) + rect.height;
}

void DepthShiftPass::Idle() {
    if (!vk || !device) {
        return;
    }
    if (in_flight) {
        vk->vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        in_flight = false;
        uint64_t ts[2] = {};
        if (timestamp_period > 0.0f &&
            vk->vkGetQueryPoolResults(device, timestamps, 0, 2, sizeof(ts), ts, sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
            ts[1] >= ts[0]) {
            DynamicRes::NotePicturePassGpu(static_cast<double>(ts[1] - ts[0]) * timestamp_period * 1e-6);
        }
    }
    for (VkImageView v : frame_views) {
        vk->vkDestroyImageView(device, v, nullptr);
    }
    frame_views.clear();
}

bool DepthShiftPass::Make(const CoreFrame& frame, const ZBufferSettings& s, float holo,
                          float max_shift, CoreFrame* out) {
    // No depth: the eye passes alone over the last shift map (easing out), if it fits.
    const bool reuse = !frame.depth.image;
    if (!vk || frame.stereo || !frame.color.image ||
        frame.color.layout == VK_IMAGE_LAYOUT_UNDEFINED ||
        (reuse ? !CanReuseMap(frame) : frame.depth.layout == VK_IMAGE_LAYOUT_UNDEFINED)) {
        return false;
    }
    const PixelRect rect = frame.RectOf(Eye::Left);
    if (rect.Empty()) {
        return false;
    }
    Idle(); // one frame in flight: its command buffer, sets and views are free
    const uint32_t frame_w = static_cast<uint32_t>(rect.x) + rect.width;
    const uint32_t frame_h = static_cast<uint32_t>(rect.y) + rect.height;
    const VkFormat out_format = frame.color.format;
    const VkPipeline map_pipeline = PipelineFor(kMapFormat, map_frag);
    const VkPipeline eye_pipeline = PipelineFor(out_format, eye_frag);
    if (!map_pipeline || !eye_pipeline) {
        return false;
    }
    if (shift_map.width != frame_w || shift_map.height != frame_h) {
        map_valid = false;
        if (!MakeImage(shift_map, kMapFormat, frame_w, frame_h, RenderPassFor(kMapFormat))) {
            VR_LOG_ERROR("Z-Buffer 3D: no memory for a %ux%u shift map", frame_w, frame_h);
            return false;
        }
    }
    if ((eyes.width != 2 * rect.width || eyes.height != rect.height || eyes.format != out_format) &&
        !MakeImage(eyes, out_format, 2 * rect.width, rect.height, RenderPassFor(out_format))) {
        VR_LOG_ERROR("Z-Buffer 3D: no memory for %ux%u eyes", 2 * rect.width, rect.height);
        return false;
    }
    const bool depth_aspect = IsDepthFormat(frame.depth.format);
    const VkImageView color_view = ViewOf(frame.color, false);
    const VkImageView depth_view = reuse ? VK_NULL_HANDLE : ViewOf(frame.depth, depth_aspect);
    if (!color_view || (!reuse && !depth_view)) {
        VR_LOG_ERROR("Z-Buffer 3D: no view of the core's images");
        return false;
    }
    const VkImageLayout color_read = ReadInPlace(frame.color.layout)
                                         ? frame.color.layout
                                         : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkImageLayout depth_read =
        ReadInPlace(frame.depth.layout)
            ? frame.depth.layout
            : (depth_aspect ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                            : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    {
        VkDescriptorImageInfo map_infos[2] = {{linear, color_view, color_read},
                                              {nearest, depth_view, depth_read}};
        VkDescriptorImageInfo eye_infos[2] = {{linear, color_view, color_read},
                                              {nearest, shift_map.view,
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet w[4]{};
        // Reusing the map: only the eye pass's set (its map is the last one, already drawn).
        const int first = reuse ? 2 : 0;
        for (int i = first; i < 4; i++) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = i < 2 ? map_set : eye_set;
            w[i].dstBinding = static_cast<uint32_t>(i % 2);
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[i].pImageInfo = i < 2 ? &map_infos[i] : &eye_infos[i - 2];
        }
        vk->vkUpdateDescriptorSets(device, static_cast<uint32_t>(4 - first), w + first, 0, nullptr);
    }

    vk->vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk->vkBeginCommandBuffer(cmd, &cbbi);
    if (timestamp_period > 0.0f) {
        vk->vkCmdResetQueryPool(cmd, timestamps, 0, 2);
        vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamps, 0);
    }

    // The core's images: its writes (any stage) before our reads, moved to a readable layout and
    // back after the passes where they aren't readable in place.
    VkImageMemoryBarrier before[2]{};
    VkImageMemoryBarrier after[2]{};
    uint32_t n_after = 0;
    const ScreenImage* sources[2] = {&frame.color, &frame.depth};
    const VkImageLayout reads[2] = {color_read, depth_read};
    const uint32_t n_sources = reuse ? 1 : 2;
    for (uint32_t i = 0; i < n_sources; i++) {
        VkImageMemoryBarrier& b = before[i];
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = sources[i]->layout;
        b.newLayout = reads[i];
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = sources[i]->image;
        b.subresourceRange = {static_cast<VkImageAspectFlags>(i == 1 && depth_aspect
                                                                  ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                  : VK_IMAGE_ASPECT_COLOR_BIT),
                              0, 1, sources[i]->layer, 1};
        if (reads[i] != sources[i]->layout) {
            VkImageMemoryBarrier a = b;
            a.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            a.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            a.oldLayout = reads[i];
            a.newLayout = sources[i]->layout;
            after[n_after++] = a;
        }
    }
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                             n_sources, before);

    const VkClearValue clear{};
    const auto pass = [&](const Image& target, VkPipeline pipeline, VkDescriptorSet set,
                          auto&& draws) {
        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = RenderPassFor(target.format);
        rpbi.framebuffer = target.framebuffer;
        rpbi.renderArea = {{0, 0}, {target.width, target.height}};
        rpbi.clearValueCount = 1;
        rpbi.pClearValues = &clear;
        vk->vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0, 1,
                                    &set, 0, nullptr);
        draws();
        vk->vkCmdEndRenderPass(cmd);
    };
    const auto draw = [&](const VkRect2D& area, const DepthShiftPush& push) {
        const VkViewport vp{static_cast<float>(area.offset.x), static_cast<float>(area.offset.y),
                            static_cast<float>(area.extent.width),
                            static_cast<float>(area.extent.height), 0.0f, 1.0f};
        vk->vkCmdSetViewport(cmd, 0, 1, &vp);
        vk->vkCmdSetScissor(cmd, 0, 1, &area);
        vk->vkCmdPushConstants(cmd, pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                               &push);
        vk->vkCmdDraw(cmd, 3, 1, 0, 0);
    };
    // The shift map, both eyes': over the picture (kept as it is while easing out).
    if (!reuse) {
        pass(shift_map, map_pipeline, map_set, [&] {
            draw({{rect.x, rect.y}, {rect.width, rect.height}},
                 DepthShiftPushFor(rect, frame.depth_reversed, frame.depth_linear,
                                   frame.depth_linear, s, -1, holo, max_shift));
        });
    }
    // Each eye over the map, side by side (easing out: the map's depth's flags).
    const bool reversed = reuse ? map_reversed : frame.depth_reversed;
    const bool linear = reuse ? map_linear : frame.depth_linear;
    pass(eyes, eye_pipeline, eye_set, [&] {
        for (int eye = 0; eye < 2; eye++) {
            draw({{static_cast<int32_t>(eye * rect.width), 0}, {rect.width, rect.height}},
                 DepthShiftPushFor(rect, reversed, linear, linear, s, eye, holo, max_shift));
        }
    });
    if (n_after) {
        vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                                 n_after, after);
    }
    if (timestamp_period > 0.0f) {
        vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps, 1);
    }
    vk->vkEndCommandBuffer(cmd);

    std::vector<VkPipelineStageFlags> wait_stages(frame.wait_semaphore_count,
                                                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = frame.wait_semaphore_count;
    si.pWaitSemaphores = frame.wait_semaphores;
    si.pWaitDstStageMask = wait_stages.data();
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vk->vkResetFences(device, 1, &fence);
    const VkResult r = queue_lock->With([&] { return vk->vkQueueSubmit(queue, 1, &si, fence); });
    if (r != VK_SUCCESS) {
        VR_LOG_ERROR("Z-Buffer 3D: vkQueueSubmit: %d", static_cast<int>(r));
        return false;
    }
    in_flight = true;
    if (!reuse) {
        map_valid = true;
        map_reversed = frame.depth_reversed;
        map_linear = frame.depth_linear;
    }
    if (logged < 2 && !reuse) {
        logged++;
        const DepthShiftPush l =
            DepthShiftPushFor(rect, frame.depth_reversed, frame.depth_linear, frame.depth_linear, s,
                              0, holo, max_shift);
        VR_LOG_INFO("Z-Buffer 3D: %ux%u eyes from a %ux%u picture (depth format %d%s%s), %.1f "
                    "pixels per eye, HUD %.1f, convergence %.1f",
                    eyes.width, eyes.height, rect.width, rect.height,
                    static_cast<int>(frame.depth.format), frame.depth_reversed ? ", reversed" : "",
                    frame.depth_linear ? ", linear" : "", l.shift[0], l.layer[2], l.more[3]);
    }

    *out = frame;
    out->color = {};
    out->color.image = eyes.image;
    out->color.view = eyes.view;
    out->color.format = out_format;
    out->color.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    out->color.width = eyes.width;
    out->color.height = eyes.height;
    out->right = {};
    out->eye_rect[0] = {0, 0, rect.width, rect.height};
    out->eye_rect[1] = {static_cast<int32_t>(rect.width), 0, rect.width, rect.height};
    out->stereo = true;
    out->depth = {};
    out->wait_semaphores = nullptr;
    out->wait_semaphore_count = 0;
    return true;
}

} // namespace PSXR::VR
