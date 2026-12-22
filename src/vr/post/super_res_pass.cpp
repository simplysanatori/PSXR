// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// PSXR super resolution: Azahar VR's DrawSuperRes, Sgsr2Pipeline and EnsureSgsr2History
// (vk_post_process.cpp, fix/super-res-stabilise 3bb6fc016) on plain Vulkan, after PSXR's Shader
// pass (post_process.cpp). Changes for PSXR:
// - each eye's rectangle of the core's image is the source (uv_rect in pixels, as the Shader pass);
// - both eyes in one command buffer and one submit, with a GPU timestamp pair around them;
// - SGSR 2's history is one image per eye (Azahar's slots 0 and 1), started again when the size or
//   the mode changes and when a game stops or starts (ResetHistory).

#include "vr/post/super_res_pass.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "vr/dynamic_res.h"
#include "vr/log.h"
#include "vr/post/glsl_compile.h"
#include "vr/post/post_shaders.h"

namespace PSXR::VR::Post {

#define PSXR_SR_FNS(X)                                                                             \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout)                          \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout)           \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets)               \
    X(vkUpdateDescriptorSets) X(vkCreateShaderModule) X(vkDestroyShaderModule)                     \
    X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateFramebuffer) X(vkDestroyFramebuffer)      \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory)        \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkCreateCommandPool) X(vkDestroyCommandPool)             \
    X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer)                    \
    X(vkEndCommandBuffer) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences)   \
    X(vkQueueSubmit) X(vkQueueWaitIdle) X(vkCreateQueryPool) X(vkDestroyQueryPool)                 \
    X(vkGetQueryPoolResults) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkCmdPipelineBarrier) \
    X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets)  \
    X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw) X(vkCmdCopyImage)

struct SuperResPass::Fns {
#define PSXR_SR_DECLARE(name) PFN_##name name = nullptr;
    PSXR_SR_FNS(PSXR_SR_DECLARE)
#undef PSXR_SR_DECLARE
};

struct SuperResPass::Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
};

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;

// Azahar's BuiltinPush (the Shader pass's too).
struct SrPush {
    float src_w, src_h, dst_w, dst_h;
    float base_w, base_h, cc_mode, has_history; ///< Azahar: frame_count's place, SGSR 2's flag
    float sharpness, pad0, preserve_alpha, pad1;
    float uv_left, uv_top, uv_right, uv_bottom;
};
static_assert(sizeof(SrPush) == 64);

bool ReadInPlace(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_GENERAL;
}

std::size_t Idx(SuperResMode mode) {
    return static_cast<std::size_t>(mode);
}

VkImageMemoryBarrier ImageBarrier(VkImage image, VkAccessFlags src, VkAccessFlags dst,
                                  VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}

} // namespace

SuperResPass::SuperResPass() = default;

SuperResPass::~SuperResPass() {
    Shutdown();
}

bool SuperResPass::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
                        VkDevice device_, uint32_t queue_family, VkQueue queue_,
                        QueueLock* queue_lock_) {
    device = device_;
    queue = queue_;
    queue_lock = queue_lock_;
    vk = new Fns;
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    bool ok = gdpa != nullptr;
#define PSXR_SR_LOAD(name)                                                                         \
    vk->name = reinterpret_cast<PFN_##name>(gdpa ? gdpa(device, #name) : nullptr);                 \
    if (!vk->name) {                                                                               \
        VR_LOG_ERROR("super resolution: no " #name);                                               \
        ok = false;                                                                                \
    }
    PSXR_SR_FNS(PSXR_SR_LOAD)
#undef PSXR_SR_LOAD
    auto get_mem = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(instance, "vkGetPhysicalDeviceMemoryProperties"));
    auto get_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        gipa(instance, "vkGetPhysicalDeviceProperties"));
    auto get_queues = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
        gipa(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
    if (!ok || !get_mem || !get_props || !get_queues) {
        VR_LOG_ERROR("super resolution: the pass could not be made (functions)");
        delete vk;
        vk = nullptr;
        return false;
    }
    get_mem(gpu, &memory_props);
    VkPhysicalDeviceProperties props{};
    get_props(gpu, &props);
    uint32_t nq = 0;
    get_queues(gpu, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq);
    get_queues(gpu, &nq, qf.data());
    if (queue_family < nq && qf[queue_family].timestampValidBits > 0) {
        timestamp_period = props.limits.timestampPeriod;
    }

    // Azahar's render pass (the Shader pass's): one RGBA8 attachment, left SHADER_READ_ONLY_OPTIMAL.
    VkAttachmentDescription attachment{};
    attachment.format = kFormat;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[0].dstStageMask =
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    deps[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1;
    rpci.pAttachments = &attachment;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 2;
    rpci.pDependencies = deps;
    ok &= vk->vkCreateRenderPass(device, &rpci, nullptr, &render_pass) == VK_SUCCESS;

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxAnisotropy = 1.0f;
    ok &= vk->vkCreateSampler(device, &sci, nullptr, &sampler) == VK_SUCCESS;

    // Azahar's kBuiltinBindings and kSgsr2Bindings.
    const VkDescriptorSetLayoutBinding bindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SrPush)};
    for (uint32_t l = 0; l < 2; l++) {
        VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dslci.bindingCount = l + 1;
        dslci.pBindings = bindings;
        ok &= vk->vkCreateDescriptorSetLayout(device, &dslci, nullptr, &set_layouts[l]) ==
              VK_SUCCESS;
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &set_layouts[l];
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &range;
        ok &= vk->vkCreatePipelineLayout(device, &plci, nullptr, &layouts[l]) == VK_SUCCESS;
    }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 4;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &size;
    ok &= vk->vkCreateDescriptorPool(device, &dpci, nullptr, &pool) == VK_SUCCESS;
    if (ok) {
        const VkDescriptorSetLayout ls[4] = {set_layouts[0], set_layouts[0], set_layouts[1],
                                             set_layouts[1]};
        VkDescriptorSet out[4] = {};
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 4;
        dsai.pSetLayouts = ls;
        ok &= vk->vkAllocateDescriptorSets(device, &dsai, out) == VK_SUCCESS;
        sets[0][0] = out[0];
        sets[0][1] = out[1];
        sets[1][0] = out[2];
        sets[1][1] = out[3];
    }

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
    if (timestamp_period > 0.0f) {
        VkQueryPoolCreateInfo qpci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qpci.queryCount = 2;
        if (vk->vkCreateQueryPool(device, &qpci, nullptr, &timestamps) != VK_SUCCESS) {
            timestamps = VK_NULL_HANDLE;
        }
    }
    // The GLSL on its own thread (as the Shader pass): the core's thread never waits for glslang.
    spv_thread = std::thread([this] {
        const auto start = std::chrono::steady_clock::now();
        spv_vert = CompileGLSL(BuiltinVertSource(), ShaderStage::Vertex);
        for (SuperResMode m : {SuperResMode::AmdCas, SuperResMode::Sgsr1, SuperResMode::Sgsr2}) {
            spv_frags[Idx(m)] = CompileGLSL(SuperResFragSource(m), ShaderStage::Fragment);
        }
        spv_ready.store(true, std::memory_order_release);
        VR_LOG_INFO("super resolution: shaders compiled (%.0f ms, own thread)",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                        .count());
    });
    for (int e = 0; e < 2; e++) {
        eyes[e] = std::make_unique<Image>();
        history[e] = std::make_unique<Image>();
    }
    if (!ok) {
        VR_LOG_ERROR("super resolution: the pass could not be made");
    }
    return ok;
}

void SuperResPass::Shutdown() {
    if (spv_thread.joinable()) {
        spv_thread.join();
    }
    if (!vk) {
        return;
    }
    if (device) {
        Idle();
        for (int e = 0; e < 2; e++) {
            for (auto* img : {eyes[e].get(), history[e].get()}) {
                if (img) {
                    DestroyImage(*img);
                }
            }
        }
        for (std::size_t i = 0; i < pipelines.size(); i++) {
            vk->vkDestroyPipeline(device, pipelines[i], nullptr);
            vk->vkDestroyShaderModule(device, frags[i], nullptr);
        }
        pipelines.fill(VK_NULL_HANDLE);
        frags.fill(VK_NULL_HANDLE);
        vk->vkDestroyShaderModule(device, vert, nullptr);
        vk->vkDestroyQueryPool(device, timestamps, nullptr);
        vk->vkDestroyFence(device, fence, nullptr);
        vk->vkDestroyCommandPool(device, command_pool, nullptr);
        vk->vkDestroyDescriptorPool(device, pool, nullptr);
        for (int l = 0; l < 2; l++) {
            vk->vkDestroyPipelineLayout(device, layouts[l], nullptr);
            vk->vkDestroyDescriptorSetLayout(device, set_layouts[l], nullptr);
        }
        vk->vkDestroySampler(device, sampler, nullptr);
        vk->vkDestroyRenderPass(device, render_pass, nullptr);
    }
    delete vk;
    vk = nullptr;
    device = VK_NULL_HANDLE;
}

bool SuperResPass::MakeImage(Image& img, uint32_t width, uint32_t height, VkImageUsageFlags usage,
                             bool framebuffer) {
    DestroyImage(img);
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = kFormat;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vk->vkCreateImage(device, &ici, nullptr, &img.image) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vk->vkGetImageMemoryRequirements(device, img.image, &req);
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < memory_props.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (memory_props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            type = i;
            break;
        }
    }
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vk->vkAllocateMemory(device, &mai, nullptr, &img.memory) != VK_SUCCESS ||
        vk->vkBindImageMemory(device, img.image, img.memory, 0) != VK_SUCCESS) {
        DestroyImage(img);
        return false;
    }
    VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivci.image = img.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = kFormat;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vk->vkCreateImageView(device, &ivci, nullptr, &img.view) != VK_SUCCESS) {
        DestroyImage(img);
        return false;
    }
    if (framebuffer) {
        VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fbci.renderPass = render_pass;
        fbci.attachmentCount = 1;
        fbci.pAttachments = &img.view;
        fbci.width = width;
        fbci.height = height;
        fbci.layers = 1;
        if (vk->vkCreateFramebuffer(device, &fbci, nullptr, &img.framebuffer) != VK_SUCCESS) {
            DestroyImage(img);
            return false;
        }
    }
    img.width = width;
    img.height = height;
    return true;
}

void SuperResPass::DestroyImage(Image& img) {
    if (img.framebuffer) {
        vk->vkDestroyFramebuffer(device, img.framebuffer, nullptr);
    }
    if (img.view) {
        vk->vkDestroyImageView(device, img.view, nullptr);
    }
    if (img.image) {
        vk->vkDestroyImage(device, img.image, nullptr);
    }
    if (img.memory) {
        vk->vkFreeMemory(device, img.memory, nullptr);
    }
    img = Image{};
}

VkShaderModule SuperResPass::Module(const std::vector<uint32_t>& spv) {
    if (spv.empty()) {
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = spv.size() * sizeof(uint32_t);
    smci.pCode = spv.data();
    VkShaderModule m = VK_NULL_HANDLE;
    if (vk->vkCreateShaderModule(device, &smci, nullptr, &m) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return m;
}

VkPipeline SuperResPass::Pipeline(SuperResMode mode) {
    const std::size_t index = Idx(mode);
    if (mode == SuperResMode::Off || index >= pipelines.size() || failed[index]) {
        return VK_NULL_HANDLE;
    }
    if (pipelines[index]) {
        return pipelines[index];
    }
    if (!spv_ready.load(std::memory_order_acquire)) {
        return VK_NULL_HANDLE; // the picture is shown as it is until the shaders are compiled
    }
    if (!vert) {
        vert = Module(spv_vert);
    }
    frags[index] = Module(spv_frags[index]);
    if (vert && frags[index]) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vert;
        stages[0].pName = "main";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = frags[index];
        stages[1].pName = "main";
        VkPipelineVertexInputStateCreateInfo vi{
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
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
        rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
        rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms{
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blend{};
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb{
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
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
        gpci.layout = layouts[mode == SuperResMode::Sgsr2 ? 1 : 0];
        gpci.renderPass = render_pass;
        if (vk->vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpci, nullptr,
                                          &pipelines[index]) != VK_SUCCESS) {
            pipelines[index] = VK_NULL_HANDLE;
        }
    }
    if (!pipelines[index]) {
        VR_LOG_ERROR("super resolution: the %s pipeline could not be made", SuperResLabel(mode));
        failed[index] = true;
        return VK_NULL_HANDLE;
    }
    VR_LOG_INFO("super resolution: %s ready", SuperResLabel(mode));
    return pipelines[index];
}

VkImageView SuperResPass::SourceView(const ScreenImage& image) {
    if (image.view) {
        return image.view;
    }
    VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivci.image = image.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = image.format;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, image.layer, 1};
    VkImageView view = VK_NULL_HANDLE;
    if (vk->vkCreateImageView(device, &ivci, nullptr, &view) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    frame_views.push_back(view);
    return view;
}

void SuperResPass::FreeFrameViews() {
    for (VkImageView v : frame_views) {
        vk->vkDestroyImageView(device, v, nullptr);
    }
    frame_views.clear();
}

bool SuperResPass::Wait() {
    if (!in_flight) {
        return true;
    }
    const VkResult r = vk->vkWaitForFences(device, 1, &fence, VK_TRUE, 2'000'000'000ull);
    if (r != VK_SUCCESS) {
        VR_LOG_ERROR("super resolution: the pass did not finish (%d)", static_cast<int>(r));
        return false;
    }
    in_flight = false;
    if (timed) {
        uint64_t ts[2] = {};
        if (vk->vkGetQueryPoolResults(device, timestamps, 0, 2, sizeof(ts), ts, sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
            ts[1] >= ts[0]) {
            const double ms = static_cast<double>(ts[1] - ts[0]) * timestamp_period * 1e-6;
            DynamicRes::NotePicturePassGpu(ms);
            gpu_ms_sum += ms;
            gpu_ms_count++;
        }
        timed = false;
    }
    return true;
}

void SuperResPass::Idle() {
    if (!vk || !device) {
        return;
    }
    Wait();
    FreeFrameViews();
}

void SuperResPass::ResetHistory() {
    history_valid[0] = history_valid[1] = false;
}

double SuperResPass::TakeGpuMs() {
    if (gpu_ms_count == 0) {
        return -1.0;
    }
    const double ms = gpu_ms_sum / gpu_ms_count;
    gpu_ms_sum = 0.0;
    gpu_ms_count = 0;
    return ms;
}

bool SuperResPass::EnsureTargets(uint32_t width, uint32_t height, bool want_history) {
    const bool eyes_ok = eyes[0]->width == width && eyes[0]->height == height &&
                         eyes[1]->width == width && eyes[1]->height == height;
    const bool history_ok = !want_history || (history[0]->width == width &&
                                              history[0]->height == height &&
                                              history[1]->width == width &&
                                              history[1]->height == height);
    if (eyes_ok && history_ok) {
        return true;
    }
    // The screen pass (or the Shader pass) may still read the old ones: the queue goes idle
    // first. Only when the size changes or SGSR 2 is first chosen.
    queue_lock->With([&] { return vk->vkQueueWaitIdle(queue); });
    bool ok = true;
    for (int e = 0; e < 2 && !eyes_ok; e++) {
        ok &= MakeImage(*eyes[e], width, height,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                            VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                        true);
    }
    for (int e = 0; e < 2 && !history_ok; e++) {
        ok &= MakeImage(*history[e], width, height,
                        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false);
    }
    ResetHistory();
    if (!ok) {
        VR_LOG_ERROR("super resolution: no %ux%u targets", width, height);
        for (int e = 0; e < 2; e++) {
            DestroyImage(*eyes[e]);
            DestroyImage(*history[e]);
        }
    } else {
        VR_LOG_INFO("super resolution: targets %ux%u per eye%s", width, height,
                    want_history ? " (with history)" : "");
    }
    return ok;
}

bool SuperResPass::Apply(const CoreFrame& in, const SuperResParams& params, CoreFrame* out) {
    if (!vk || params.mode == SuperResMode::Off || !in.HasPicture() ||
        in.color.image == VK_NULL_HANDLE) {
        return false;
    }
    const VkPipeline pipe = Pipeline(params.mode);
    if (!pipe) {
        return false;
    }
    Idle(); // the last frame's work and views are done with

    const bool sgsr2 = params.mode == SuperResMode::Sgsr2;
    if (params.mode != history_mode) {
        ResetHistory();
        history_mode = params.mode;
    }
    const bool stereo = in.stereo && !in.eye_rect[1].Empty();
    const int n_eyes = stereo ? 2 : 1;
    const ScreenImage* sources[2] = {&in.ImageOf(Eye::Left), &in.ImageOf(Eye::Right)};
    const PixelRect rects[2] = {in.RectOf(Eye::Left), in.RectOf(Eye::Right)};
    // One size for both eyes (as the Shader pass).
    const uint32_t src_w = std::max(rects[0].width, stereo ? rects[1].width : 0u);
    const uint32_t src_h = std::max(rects[0].height, stereo ? rects[1].height : 0u);
    const uint32_t scale = std::max(1u, sources[0]->scale);
    const uint32_t base_w = std::max(1u, src_w / scale);
    const uint32_t base_h = std::max(1u, src_h / scale);
    const auto [dst_w, dst_h] = SuperResOutputSize(base_w, base_h, src_w, src_h, params.mode);
    if (!EnsureTargets(dst_w, dst_h, sgsr2)) {
        return false;
    }
    VkImageView views[2] = {};
    for (int e = 0; e < n_eyes; e++) {
        if (sources[e]->image == VK_NULL_HANDLE ||
            sources[e]->layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            return false;
        }
        views[e] = SourceView(*sources[e]);
        if (!views[e]) {
            return false;
        }
    }

    vk->vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk->vkBeginCommandBuffer(cmd, &cbbi);
    timed = timestamps != VK_NULL_HANDLE;
    if (timed) {
        vk->vkCmdResetQueryPool(cmd, timestamps, 0, 2);
        vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamps, 0);
    }

    // The core's images, as the Shader pass: its writes before our reads; another layout is moved
    // to SHADER_READ_ONLY_OPTIMAL and back afterwards.
    VkImageMemoryBarrier before[2]{};
    VkImageMemoryBarrier after[2]{};
    uint32_t n_before = 0, n_after = 0;
    VkImageLayout read_layout[2] = {};
    for (int e = 0; e < n_eyes; e++) {
        const ScreenImage& src = *sources[e];
        read_layout[e] = ReadInPlace(src.layout) ? src.layout : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (e == 1 && sources[1]->image == sources[0]->image) {
            break; // packed: one image
        }
        VkImageMemoryBarrier b = ImageBarrier(src.image, VK_ACCESS_MEMORY_WRITE_BIT,
                                              VK_ACCESS_SHADER_READ_BIT, src.layout, read_layout[e]);
        b.subresourceRange.baseArrayLayer = src.layer;
        before[n_before++] = b;
        if (!ReadInPlace(src.layout)) {
            VkImageMemoryBarrier a = b;
            a.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            a.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            a.oldLayout = b.newLayout;
            a.newLayout = src.layout;
            after[n_after++] = a;
        }
    }
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                             n_before, before);

    const VkPipelineLayout pl = layouts[sgsr2 ? 1 : 0];
    for (int e = 0; e < n_eyes; e++) {
        const PixelRect& r = rects[e];
        const bool have_hist = sgsr2 && history_valid[e];
        SrPush push{};
        push.src_w = static_cast<float>(src_w);
        push.src_h = static_cast<float>(src_h);
        push.dst_w = static_cast<float>(dst_w);
        push.dst_h = static_cast<float>(dst_h);
        push.base_w = static_cast<float>(base_w);
        push.base_h = static_cast<float>(base_h);
        push.has_history = have_hist ? 1.0f : 0.0f;
        push.sharpness = std::clamp(params.sharpness, 0.0f, 1.0f);
        push.uv_left = static_cast<float>(r.x);
        push.uv_top = static_cast<float>(r.y);
        push.uv_right = static_cast<float>(r.x + static_cast<int32_t>(r.width));
        push.uv_bottom = static_cast<float>(r.y + static_cast<int32_t>(r.height));

        const VkDescriptorSet set = sets[sgsr2 ? 1 : 0][e];
        VkDescriptorImageInfo infos[2] = {
            {sampler, views[e], read_layout[e]},
            // Azahar: no history yet, the picture itself is bound (and not read: has_history 0).
            have_hist ? VkDescriptorImageInfo{sampler, history[e]->view,
                                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
                      : VkDescriptorImageInfo{sampler, views[e], read_layout[e]},
        };
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = 0;
        w.descriptorCount = sgsr2 ? 2 : 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = infos;
        vk->vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);

        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = render_pass;
        rpbi.framebuffer = eyes[e]->framebuffer;
        rpbi.renderArea = {{0, 0}, {dst_w, dst_h}};
        vk->vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport vp{0.0f, 0.0f, static_cast<float>(dst_w), static_cast<float>(dst_h),
                            0.0f, 1.0f};
        const VkRect2D area{{0, 0}, {dst_w, dst_h}};
        vk->vkCmdSetViewport(cmd, 0, 1, &vp);
        vk->vkCmdSetScissor(cmd, 0, 1, &area);
        vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0,
                                    nullptr);
        vk->vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
        vk->vkCmdDraw(cmd, 3, 1, 0, 0);
        vk->vkCmdEndRenderPass(cmd);

        if (sgsr2) {
            // Azahar's DrawSuperRes: the output is copied into the eye's history for the next
            // frame, and both go back to SHADER_READ_ONLY_OPTIMAL.
            const VkImageMemoryBarrier pre[2] = {
                ImageBarrier(eyes[e]->image, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                             VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                             VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL),
                ImageBarrier(history[e]->image,
                             history_valid[e] ? VkAccessFlags{VK_ACCESS_SHADER_READ_BIT} : VkAccessFlags{},
                             VK_ACCESS_TRANSFER_WRITE_BIT,
                             history_valid[e] ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                              : VK_IMAGE_LAYOUT_UNDEFINED,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
            };
            vk->vkCmdPipelineBarrier(cmd,
                                     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2,
                                     pre);
            VkImageCopy region{};
            region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.extent = {dst_w, dst_h, 1};
            vk->vkCmdCopyImage(cmd, eyes[e]->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               history[e]->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            const VkImageMemoryBarrier post[2] = {
                ImageBarrier(eyes[e]->image, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                             VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
                ImageBarrier(history[e]->image, VK_ACCESS_TRANSFER_WRITE_BIT,
                             VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
            };
            vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                                     nullptr, 2, post);
            history_valid[e] = true;
        }
    }

    if (n_after) {
        vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                                 n_after, after);
    }
    if (timed) {
        vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps, 1);
    }
    vk->vkEndCommandBuffer(cmd);

    std::vector<VkPipelineStageFlags> wait_stages(in.wait_semaphore_count,
                                                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = in.wait_semaphore_count;
    si.pWaitSemaphores = in.wait_semaphores;
    si.pWaitDstStageMask = wait_stages.data();
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vk->vkResetFences(device, 1, &fence);
    const VkResult r = queue_lock->With([&] { return vk->vkQueueSubmit(queue, 1, &si, fence); });
    if (r != VK_SUCCESS) {
        VR_LOG_ERROR("super resolution: vkQueueSubmit: %d", static_cast<int>(r));
        timed = false;
        ResetHistory();
        return false;
    }
    in_flight = true;

    // The frame the next pass shows: this pass's images, one per eye.
    *out = in;
    out->depth = {};
    out->wait_semaphores = nullptr;
    out->wait_semaphore_count = 0;
    for (int e = 0; e < 2; e++) {
        ScreenImage& img = e == 0 ? out->color : out->right;
        img = {};
        if (e == 1 && !stereo) {
            break;
        }
        img.image = eyes[e]->image;
        img.view = eyes[e]->view;
        img.format = kFormat;
        img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        img.width = dst_w;
        img.height = dst_h;
        // The Shader pass after this one finds the console's own pixels from it.
        img.scale = std::max(1u, dst_h / base_h);
        img.max_scale = img.scale;
        out->eye_rect[e] = {0, 0, dst_w, dst_h};
    }
    if (!stereo) {
        out->eye_rect[1] = {};
    }
    return true;
}

} // namespace PSXR::VR::Post
