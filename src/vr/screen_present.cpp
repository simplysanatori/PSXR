// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/screen_present.h"

#include <algorithm>
#include <cstring>

#include "vr/log.h"
#include "vr/test_gpu.h"
#include "vr/screen_spv.h"

namespace PSXR::VR {

#define PSXR_VR_SCREEN_FNS(X)                                                                      \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout)                          \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout)           \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets)               \
    X(vkUpdateDescriptorSets) X(vkCreateShaderModule) X(vkDestroyShaderModule)                     \
    X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateFramebuffer) X(vkDestroyFramebuffer)      \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers)                     \
    X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence)         \
    X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkQueueSubmit) X(vkQueueWaitIdle)      \
    X(vkCmdPipelineBarrier) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline)     \
    X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor)        \
    X(vkCmdDraw)

struct ScreenPresenter::Fns {
#define PSXR_VR_DECLARE(name) PFN_##name name = nullptr;
    PSXR_VR_SCREEN_FNS(PSXR_VR_DECLARE)
#undef PSXR_VR_DECLARE
};

namespace {

struct Push {
    float src[4];
    uint32_t flags;
};

bool IsSrgb(VkFormat format) {
    return format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB ||
           format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

bool ReadInPlace(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_GENERAL;
}

} // namespace

ScreenPresenter::~ScreenPresenter() {
    Shutdown();
}

bool ScreenPresenter::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance,
                           VkPhysicalDevice gpu_, VkDevice device_, uint32_t queue_family_,
                           VkQueue queue_, QueueLock* queue_lock_) {
    device = device_;
    gpu = gpu_;
    queue = queue_;
    queue_family = queue_family_;
    queue_lock = queue_lock_;
    vk = new Fns;
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    bool ok = gdpa != nullptr;
#define PSXR_VR_LOAD(name)                                                                         \
    vk->name = reinterpret_cast<PFN_##name>(gdpa ? gdpa(device, #name) : nullptr);                 \
    if (!vk->name) {                                                                               \
        VR_LOG_ERROR("screen: no " #name);                                                         \
        ok = false;                                                                                \
    }
    PSXR_VR_SCREEN_FNS(PSXR_VR_LOAD)
#undef PSXR_VR_LOAD
    if (!ok) {
        return false;
    }

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 0.0f;
    ok &= vk->vkCreateSampler(device, &sci, nullptr, &sampler) == VK_SUCCESS;

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 1;
    dslci.pBindings = &binding;
    ok &= vk->vkCreateDescriptorSetLayout(device, &dslci, nullptr, &set_layout) == VK_SUCCESS;

    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                              sizeof(Push)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &set_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &range;
    ok &= vk->vkCreatePipelineLayout(device, &plci, nullptr, &pipeline_layout) == VK_SUCCESS;

    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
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
        ok &= vk->vkAllocateDescriptorSets(device, &dsai, sets) == VK_SUCCESS;
    }

    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = sizeof(Shaders::kScreenVert);
    smci.pCode = Shaders::kScreenVert;
    ok &= vk->vkCreateShaderModule(device, &smci, nullptr, &vert) == VK_SUCCESS;
    smci.codeSize = sizeof(Shaders::kScreenFrag);
    smci.pCode = Shaders::kScreenFrag;
    ok &= vk->vkCreateShaderModule(device, &smci, nullptr, &frag) == VK_SUCCESS;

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
        VR_LOG_ERROR("screen: the screen pass could not be made");
    }
    return ok;
}

void ScreenPresenter::Shutdown() {
    if (!vk) {
        return;
    }
    if (device) {
        Idle();
        for (auto& [image, t] : targets) {
            DestroyTarget(t);
        }
        targets.clear();
        for (auto& [format, p] : pipelines) {
            vk->vkDestroyPipeline(device, p, nullptr);
        }
        pipelines.clear();
        for (auto& [format, rp] : render_passes) {
            vk->vkDestroyRenderPass(device, rp, nullptr);
        }
        render_passes.clear();
        vk->vkDestroyFence(device, fence, nullptr);
        vk->vkDestroyCommandPool(device, command_pool, nullptr);
        vk->vkDestroyShaderModule(device, vert, nullptr);
        vk->vkDestroyShaderModule(device, frag, nullptr);
        vk->vkDestroyDescriptorPool(device, pool, nullptr);
        vk->vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
        vk->vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
        vk->vkDestroySampler(device, sampler, nullptr);
    }
    delete vk;
    vk = nullptr;
    device = VK_NULL_HANDLE;
}

VkRenderPass ScreenPresenter::RenderPassFor(VkFormat format) {
    auto it = render_passes.find(format);
    if (it != render_passes.end()) {
        return it->second;
    }
    VkAttachmentDescription att{};
    att.format = format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; // the gap between packed eyes stays black
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    // OpenXR hands swapchain images out in COLOR_ATTACHMENT_OPTIMAL and wants them back so.
    att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    // Frame lesson (the Turnip GPU hang): every pass ends with its barrier. Before: whatever used
    // the image last (the compositor's read, the runtime's transitions) is done before we write.
    // After: our writes are available to the runtime's reads.
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    deps[0].dstAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    rpci.dependencyCount = 2;
    rpci.pDependencies = deps;
    VkRenderPass rp = VK_NULL_HANDLE;
    if (vk->vkCreateRenderPass(device, &rpci, nullptr, &rp) != VK_SUCCESS) {
        VR_LOG_ERROR("screen: vkCreateRenderPass failed for format %d", static_cast<int>(format));
        return VK_NULL_HANDLE;
    }
    render_passes[format] = rp;
    return rp;
}

VkPipeline ScreenPresenter::PipelineFor(VkFormat format) {
    auto it = pipelines.find(format);
    if (it != pipelines.end()) {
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
    stages[1].module = frag;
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
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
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
        VR_LOG_ERROR("screen: vkCreateGraphicsPipelines failed");
        return VK_NULL_HANDLE;
    }
    pipelines[format] = p;
    return p;
}

bool ScreenPresenter::AddTargets(const std::vector<VkImage>& images, VkFormat format,
                                 uint32_t width, uint32_t height, uint32_t layers) {
    const VkRenderPass rp = RenderPassFor(format);
    if (!rp) {
        return false;
    }
    layers = std::clamp(layers, 1u, 2u);
    for (VkImage image : images) {
        Target t;
        t.format = format;
        t.width = width;
        t.height = height;
        t.layers = layers;
        for (uint32_t l = 0; l < layers; l++) {
            VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            ivci.image = image;
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = format;
            ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, l, 1};
            if (vk->vkCreateImageView(device, &ivci, nullptr, &t.view[l]) != VK_SUCCESS) {
                DestroyTarget(t);
                return false;
            }
            VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fbci.renderPass = rp;
            fbci.attachmentCount = 1;
            fbci.pAttachments = &t.view[l];
            fbci.width = width;
            fbci.height = height;
            fbci.layers = 1;
            if (vk->vkCreateFramebuffer(device, &fbci, nullptr, &t.framebuffer[l]) != VK_SUCCESS) {
                DestroyTarget(t);
                return false;
            }
        }
        targets[image] = t;
    }
    return true;
}

void ScreenPresenter::DestroyTarget(Target& t) {
    for (uint32_t l = 0; l < 2; l++) {
        if (t.framebuffer[l]) {
            vk->vkDestroyFramebuffer(device, t.framebuffer[l], nullptr);
        }
        if (t.view[l]) {
            vk->vkDestroyImageView(device, t.view[l], nullptr);
        }
        t.framebuffer[l] = VK_NULL_HANDLE;
        t.view[l] = VK_NULL_HANDLE;
    }
}

void ScreenPresenter::ForgetTargets(const std::vector<VkImage>& images) {
    Idle(); // the last draw may still write one of them
    for (VkImage image : images) {
        auto it = targets.find(image);
        if (it == targets.end()) {
            continue;
        }
        DestroyTarget(it->second);
        targets.erase(it);
    }
}

VkImageView ScreenPresenter::SourceView(const ScreenImage& image) {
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

void ScreenPresenter::FreeFrameViews() {
    for (VkImageView v : frame_views) {
        vk->vkDestroyImageView(device, v, nullptr);
    }
    frame_views.clear();
}

bool ScreenPresenter::Wait(uint64_t timeout_ns) {
    if (!in_flight) {
        return true;
    }
    const VkResult r = vk->vkWaitForFences(device, 1, &fence, VK_TRUE, timeout_ns);
    if (r != VK_SUCCESS) {
        VR_LOG_ERROR("screen: the screen pass did not finish (%d)", static_cast<int>(r));
        return false;
    }
    TestGpu::Wait(test_done_ns);
    in_flight = false;
    return true;
}

void ScreenPresenter::Idle() {
    if (!vk || !device) {
        return;
    }
    Wait(UINT64_MAX);
    FreeFrameViews();
}

bool ScreenPresenter::Draw(const CoreFrame& frame, VkImage target_image, const Region regions[2],
                           bool stereo) {
    auto it = targets.find(target_image);
    if (it == targets.end() || !frame.HasPicture() || frame.color.image == VK_NULL_HANDLE) {
        return false;
    }
    const Target& target = it->second;
    const VkPipeline pipeline = PipelineFor(target.format);
    if (!pipeline) {
        return false;
    }
    // One draw in flight: the last one's command buffer, descriptor sets and views are free once
    // its fence signalled (normally the release thread waited for it already).
    Idle();

    const int eyes = stereo ? 2 : 1;
    const ScreenImage* sources[2] = {&frame.ImageOf(Eye::Left), &frame.ImageOf(Eye::Right)};
    for (int e = 0; e < eyes; e++) {
        const ScreenImage& src = *sources[e];
        if (src.image == VK_NULL_HANDLE || src.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            return false;
        }
        const VkImageView view = SourceView(src);
        if (!view) {
            VR_LOG_ERROR("screen: no view of the core's image");
            return false;
        }
        VkDescriptorImageInfo dii{sampler, view,
                                  ReadInPlace(src.layout)
                                      ? src.layout
                                      : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = sets[e];
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &dii;
        vk->vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
    }

    vk->vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk->vkBeginCommandBuffer(cmd, &cbbi);

    // The core's images: its writes (any stage) before our reads; an image in another layout is
    // moved to SHADER_READ_ONLY_OPTIMAL and back after the pass.
    VkImageMemoryBarrier before[2]{};
    VkImageMemoryBarrier after[2]{};
    uint32_t n_before = 0, n_after = 0;
    for (int e = 0; e < eyes; e++) {
        const ScreenImage& src = *sources[e];
        if (e == 1 && sources[1]->image == sources[0]->image) {
            break; // packed: one image
        }
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = src.layout;
        b.newLayout = ReadInPlace(src.layout) ? src.layout : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = src.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, src.layer, 1};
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

    VkClearValue clear{};
    clear.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpbi.renderPass = RenderPassFor(target.format);
    rpbi.framebuffer = target.framebuffer[0];
    rpbi.renderArea = {{0, 0}, {target.width, target.height}};
    rpbi.clearValueCount = 1;
    rpbi.pClearValues = &clear;
    // A layered target: an eye a layer, each a render pass of its own over the whole layer.
    const bool layered = target.layers == 2;
    static const Region kWhole{};
    vk->vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    for (int e = 0; e < eyes; e++) {
        if (layered && e == 1) {
            vk->vkCmdEndRenderPass(cmd);
            rpbi.framebuffer = target.framebuffer[1];
            vk->vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        }
        const Region& r = layered ? kWhole : regions[e];
        VkViewport vp{r.x * target.width, r.y * target.height, r.w * target.width,
                      r.h * target.height, 0.0f, 1.0f};
        VkRect2D sc{{static_cast<int32_t>(vp.x), static_cast<int32_t>(vp.y)},
                    {static_cast<uint32_t>(vp.width), static_cast<uint32_t>(vp.height)}};
        vk->vkCmdSetViewport(cmd, 0, 1, &vp);
        vk->vkCmdSetScissor(cmd, 0, 1, &sc);
        vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0, 1,
                                    &sets[e], 0, nullptr);
        const PixelRect rect = frame.RectOf(e == 0 ? Eye::Left : Eye::Right);
        Push push{};
        push.src[0] = static_cast<float>(rect.x);
        push.src[1] = static_cast<float>(rect.y);
        push.src[2] = static_cast<float>(rect.width);
        push.src[3] = static_cast<float>(rect.height);
        push.flags = IsSrgb(target.format) ? 1u : 0u;
        vk->vkCmdPushConstants(cmd, pipeline_layout,
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(push), &push);
        vk->vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    vk->vkCmdEndRenderPass(cmd);
    if (n_after) {
        vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                                 n_after, after);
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
        VR_LOG_ERROR("screen: vkQueueSubmit: %d", static_cast<int>(r));
        return false;
    }
    in_flight = true;
    test_done_ns = TestGpu::Queue(TestGpu::Work::Screen, uint64_t{target.width} * target.height * target.layers);
    return true;
}

} // namespace PSXR::VR
