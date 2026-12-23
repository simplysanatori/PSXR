// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR: gaze_probe.h, after Azahar VR's DepthShift::Probe and Convergence (vk_depth_shift.cpp,
// c00087c07), over plain Vulkan as depth_shift_pass.cpp is.

#include "vr/stereo/gaze_probe.h"

#include <algorithm>
#include <cstdlib>

#include "vr/log.h"
#include "vr/stereo/depth_shift_spv.h"
#include "vr/stereo/gaze_spv.h"

namespace PSXR::VR {

namespace EC = EyeConvergence;

#define PSXR_VR_GAZE_FNS(X)                                                                        \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout)                          \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout)           \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets)               \
    X(vkUpdateDescriptorSets) X(vkCreateShaderModule) X(vkDestroyShaderModule)                     \
    X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateFramebuffer) X(vkDestroyFramebuffer)      \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory)         \
    X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateBuffer) X(vkDestroyBuffer)                      \
    X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory)                          \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers)                     \
    X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence)         \
    X(vkDestroyFence) X(vkWaitForFences) X(vkGetFenceStatus) X(vkResetFences) X(vkQueueSubmit)     \
    X(vkCmdPipelineBarrier) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline)     \
    X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor)        \
    X(vkCmdDraw) X(vkCmdCopyImageToBuffer)

struct GazeProbe::Fns {
#define PSXR_VR_DECLARE(name) PFN_##name name = nullptr;
    PSXR_VR_GAZE_FNS(PSXR_VR_DECLARE)
#undef PSXR_VR_DECLARE
};

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R32G32_SFLOAT; ///< a colour attachment everywhere
constexpr uint32_t kDepthWidth = 2;
constexpr uint32_t kMatchWidth = static_cast<uint32_t>(EC::kMatchSteps);
constexpr VkDeviceSize kBufferSize = kMatchWidth * 2 * sizeof(float);
/// The match's box round the gaze: half of it, shares of the picture's width and height. Smaller
/// than the depth probe's: a box with two depths in it fits neither.
constexpr float kMatchHalfU = 0.05f, kMatchHalfV = 0.07f;

/// gaze_match.frag's push constants, in the depth passes' layout.
struct MatchPush {
    float left[4];
    float right[4];
    float gaze[4];
    float range[4];
};
static_assert(sizeof(MatchPush) <= sizeof(DepthShiftPush));

bool ReadInPlace(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_GENERAL ||
           layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ||
           layout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
}

bool IsDepthFormat(VkFormat f) {
    return f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_X8_D24_UNORM_PACK32 ||
           f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D16_UNORM_S8_UINT ||
           f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

/// PSXR_EYE_CONVERGENCE_TRACE=1 (development): each probe's numbers in the log. Never where the
/// eyes look.
bool Trace() {
    static const bool on = [] {
        const char* v = std::getenv("PSXR_EYE_CONVERGENCE_TRACE");
        return v && v[0] == '1';
    }();
    return on;
}

EC::Follower::Mode ModeOf(const CoreFrame& frame, bool zbuffer) {
    if (frame.tracked) {
        return EC::Follower::Mode::None; // Immersive: the eyes are the head's
    }
    // By what is chosen, not by the frame: a picture or two without its depth or its second eye (a
    // video, a 2D menu) keeps the convergence where it is.
    return EC::GetGeometry().kind != EC::Geometry::Kind::None ? EC::Follower::Mode::Geometry
           : zbuffer                                          ? EC::Follower::Mode::Depth
                                                              : EC::Follower::Mode::None;
}

} // namespace

GazeProbe::~GazeProbe() {
    Shutdown();
}

void GazeProbe::Init(PFN_vkGetInstanceProcAddr gipa_, VkInstance instance_, VkPhysicalDevice gpu_,
                     VkDevice device_, uint32_t queue_family_, VkQueue queue_,
                     QueueLock* queue_lock_) {
    gipa = gipa_;
    instance = instance_;
    gpu = gpu_;
    device = device_;
    queue_family = queue_family_;
    queue = queue_;
    queue_lock = queue_lock_;
}

bool GazeProbe::MakeTarget(Target& t, uint32_t width, const uint32_t* code, size_t bytes,
                           VkShaderModule vert) {
    t.width = width;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = kFormat;
    ici.extent = {width, 1, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (vk->vkCreateImage(device, &ici, nullptr, &t.image) != VK_SUCCESS) {
        return false;
    }
    VkPhysicalDeviceMemoryProperties props{};
    reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(instance, "vkGetPhysicalDeviceMemoryProperties"))(gpu, &props);
    VkMemoryRequirements req{};
    vk->vkGetImageMemoryRequirements(device, t.image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = UINT32_MAX;
    for (uint32_t i = 0; i < props.memoryTypeCount && mai.memoryTypeIndex == UINT32_MAX; i++) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            mai.memoryTypeIndex = i;
        }
    }
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vk->vkAllocateMemory(device, &mai, nullptr, &t.memory) != VK_SUCCESS ||
        vk->vkBindImageMemory(device, t.image, t.memory, 0) != VK_SUCCESS) {
        return false;
    }
    VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivci.image = t.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = kFormat;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vk->vkCreateImageView(device, &ivci, nullptr, &t.view) != VK_SUCCESS) {
        return false;
    }
    VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbci.renderPass = render_pass;
    fbci.attachmentCount = 1;
    fbci.pAttachments = &t.view;
    fbci.width = width;
    fbci.height = 1;
    fbci.layers = 1;
    if (vk->vkCreateFramebuffer(device, &fbci, nullptr, &t.framebuffer) != VK_SUCCESS) {
        return false;
    }

    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = bytes;
    smci.pCode = code;
    VkShaderModule frag = VK_NULL_HANDLE;
    if (vk->vkCreateShaderModule(device, &smci, nullptr, &frag) != VK_SUCCESS) {
        return false;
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
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(width), 1.0f, 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {width, 1}};
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.pViewports = &viewport;
    vp.scissorCount = 1;
    vp.pScissors = &scissor;
    VkPipelineRasterizationStateCreateInfo rs{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &blend;
    VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pColorBlendState = &cb;
    gpci.layout = pipeline_layout;
    gpci.renderPass = render_pass;
    const bool ok = vk->vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpci, nullptr,
                                                  &t.pipeline) == VK_SUCCESS;
    vk->vkDestroyShaderModule(device, frag, nullptr);
    return ok;
}

bool GazeProbe::Make() {
    if (!device || !gipa || !queue_lock) {
        return false;
    }
    vk = new Fns;
    const auto gdpa =
        reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    bool ok = gdpa != nullptr;
#define PSXR_VR_LOAD(name)                                                                         \
    vk->name = reinterpret_cast<PFN_##name>(gdpa ? gdpa(device, #name) : nullptr);                 \
    ok &= vk->name != nullptr;
    PSXR_VR_GAZE_FNS(PSXR_VR_LOAD)
#undef PSXR_VR_LOAD
    if (!ok) {
        delete vk;
        vk = nullptr;
        return false;
    }
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    ok &= vk->vkCreateSampler(device, &sci, nullptr, &nearest) == VK_SUCCESS;
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    ok &= vk->vkCreateSampler(device, &sci, nullptr, &linear) == VK_SUCCESS;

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
    const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DepthShiftPush)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &set_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &range;
    ok = ok && vk->vkCreatePipelineLayout(device, &plci, nullptr, &pipeline_layout) == VK_SUCCESS;
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 1;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &size;
    ok = ok && vk->vkCreateDescriptorPool(device, &dpci, nullptr, &pool) == VK_SUCCESS;
    if (ok) {
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 1;
        dsai.pSetLayouts = &set_layout;
        ok = vk->vkAllocateDescriptorSets(device, &dsai, &set) == VK_SUCCESS;
    }

    // Written whole each time, then copied out.
    VkAttachmentDescription att{};
    att.format = kFormat;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    rpci.dependencyCount = 2;
    rpci.pDependencies = deps;
    ok = ok && vk->vkCreateRenderPass(device, &rpci, nullptr, &render_pass) == VK_SUCCESS;

    if (ok) {
        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smci.codeSize = sizeof(Shaders::kDepthShiftVert);
        smci.pCode = Shaders::kDepthShiftVert;
        VkShaderModule vert = VK_NULL_HANDLE;
        ok = vk->vkCreateShaderModule(device, &smci, nullptr, &vert) == VK_SUCCESS &&
             MakeTarget(depth_row, kDepthWidth, Shaders::kGazeDepthFrag,
                        sizeof(Shaders::kGazeDepthFrag), vert) &&
             MakeTarget(match_row, kMatchWidth, Shaders::kGazeMatchFrag,
                        sizeof(Shaders::kGazeMatchFrag), vert);
        vk->vkDestroyShaderModule(device, vert, nullptr);
    }
    if (ok) {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = kBufferSize;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        ok = vk->vkCreateBuffer(device, &bci, nullptr, &buffer) == VK_SUCCESS;
    }
    if (ok) {
        VkPhysicalDeviceMemoryProperties props{};
        reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
            gipa(instance, "vkGetPhysicalDeviceMemoryProperties"))(gpu, &props);
        VkMemoryRequirements req{};
        vk->vkGetBufferMemoryRequirements(device, buffer, &req);
        // Coherent memory is there on every device; cached too where it can be (the CPU reads it).
        constexpr VkMemoryPropertyFlags kNeed =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t type = UINT32_MAX;
        for (const VkMemoryPropertyFlags want : {kNeed | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, kNeed}) {
            for (uint32_t i = 0; i < props.memoryTypeCount && type == UINT32_MAX; i++) {
                if ((req.memoryTypeBits & (1u << i)) &&
                    (props.memoryTypes[i].propertyFlags & want) == want) {
                    type = i;
                }
            }
        }
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = type;
        void* at = nullptr;
        ok = type != UINT32_MAX &&
             vk->vkAllocateMemory(device, &mai, nullptr, &buffer_memory) == VK_SUCCESS &&
             vk->vkBindBufferMemory(device, buffer, buffer_memory, 0) == VK_SUCCESS &&
             vk->vkMapMemory(device, buffer_memory, 0, VK_WHOLE_SIZE, 0, &at) == VK_SUCCESS;
        mapped = static_cast<const float*>(at);
    }
    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = queue_family;
    ok = ok && vk->vkCreateCommandPool(device, &cpci, nullptr, &command_pool) == VK_SUCCESS;
    if (ok) {
        VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cbai.commandPool = command_pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        ok = vk->vkAllocateCommandBuffers(device, &cbai, &cmd) == VK_SUCCESS;
    }
    const VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    ok = ok && vk->vkCreateFence(device, &fci, nullptr, &fence) == VK_SUCCESS;
    if (!ok) {
        Free();
    }
    return ok;
}

void GazeProbe::Free() {
    if (!vk) {
        return;
    }
    DropViews();
    vk->vkDestroyFence(device, fence, nullptr);
    vk->vkDestroyCommandPool(device, command_pool, nullptr);
    vk->vkDestroyBuffer(device, buffer, nullptr);
    vk->vkFreeMemory(device, buffer_memory, nullptr); // unmaps it
    for (Target* t : {&depth_row, &match_row}) {
        vk->vkDestroyPipeline(device, t->pipeline, nullptr);
        vk->vkDestroyFramebuffer(device, t->framebuffer, nullptr);
        vk->vkDestroyImageView(device, t->view, nullptr);
        vk->vkDestroyImage(device, t->image, nullptr);
        vk->vkFreeMemory(device, t->memory, nullptr);
        *t = {};
    }
    vk->vkDestroyRenderPass(device, render_pass, nullptr);
    vk->vkDestroyDescriptorPool(device, pool, nullptr);
    vk->vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
    vk->vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
    vk->vkDestroySampler(device, linear, nullptr);
    vk->vkDestroySampler(device, nearest, nullptr);
    fence = VK_NULL_HANDLE;
    command_pool = VK_NULL_HANDLE;
    cmd = VK_NULL_HANDLE;
    buffer = VK_NULL_HANDLE;
    buffer_memory = VK_NULL_HANDLE;
    mapped = nullptr;
    render_pass = VK_NULL_HANDLE;
    pool = VK_NULL_HANDLE;
    set = VK_NULL_HANDLE;
    pipeline_layout = VK_NULL_HANDLE;
    set_layout = VK_NULL_HANDLE;
    linear = nearest = VK_NULL_HANDLE;
    delete vk;
    vk = nullptr;
    made = false;
}

void GazeProbe::Shutdown() {
    Reset();
    Free();
    failed = false;
    device = VK_NULL_HANDLE;
}

void GazeProbe::Reset() {
    if (in_flight) {
        vk->vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        in_flight = false;
    }
    if (vk) {
        DropViews();
    }
    if (follower.GeometryValue()) {
        EC::SetLive(std::nullopt);
    }
    follower.Reset();
    flat_thing = {};
    last = {};
}

void GazeProbe::DropViews() {
    for (VkImageView v : views) {
        vk->vkDestroyImageView(device, v, nullptr);
    }
    views.clear();
}

VkImageView GazeProbe::ViewOf(const ScreenImage& image, bool depth_aspect) {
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
    views.push_back(view);
    return view;
}

bool GazeProbe::Take(EC::Probe* out) {
    if (!in_flight || vk->vkGetFenceStatus(device, fence) != VK_SUCCESS) {
        return false; // none, or the GPU isn't there yet
    }
    in_flight = false;
    DropViews();
    out->depth = flight_depth;
    out->gazed = flight_gazed;
    if (flight_depth) {
        out->value = mapped[0];
        out->found = mapped[1] > 0.5f && mapped[0] > 0.0f;
        out->rest = mapped[3] > 0.5f ? mapped[2] : 0.0f;
        return true;
    }
    std::array<float, EC::kMatchSteps> cost;
    float contrast = 0.0f;
    for (int i = 0; i < EC::kMatchSteps; i++) {
        cost[static_cast<size_t>(i)] = mapped[2 * i];
        contrast = std::max(contrast, mapped[2 * i + 1]);
    }
    out->found = EC::BestMatch(cost.data(), contrast, &flight_disparity);
    if (out->found) {
        const EC::Geometry g = EC::GetGeometry();
        out->value = std::abs(flight_disparity) <= EC::kThere
                         ? flight_convergence
                         : EC::ZeroAt(g, flight_convergence, flight_disparity);
        out->flat = flat_thing.Check(g, flight_convergence, flight_disparity, flight_u, flight_v);
        out->found = !out->flat;
    }
    return true;
}

float GazeProbe::Follow(const CoreFrame& frame, bool zbuffer) {
    const auto now = std::chrono::steady_clock::now();
    const float dt = last.time_since_epoch().count() == 0
                         ? 0.0f
                         : std::chrono::duration<float>(now - last).count();
    last = now;
    const EC::Rows rows = EC::GetRows();
    const EC::Geometry geometry = EC::GetGeometry();
    mode = ModeOf(frame, zbuffer);
    EC::Probe probe;
    const bool taken = Take(&probe);
    const bool was_live = follower.GeometryValue().has_value();
    follower.Step(mode, rows.on, EC::Gaze().valid, dt, rows.speed, geometry, taken ? &probe : nullptr);
    const std::optional<float> live = follower.GeometryValue();
    if (live || was_live) {
        EC::SetLive(live);
    }
    std::copy_backward(sent.begin(), sent.end() - 1, sent.end());
    sent[0] = live.value_or(geometry.rest);
    if (follower.Following() != logged_on) {
        logged_on = follower.Following();
        VR_LOG_INFO("Eye-Tracked Convergence: %s",
                    logged_on ? (mode == EC::Follower::Mode::Depth ? "follows the eyes (Z-Buffer 3D)"
                                                                   : "follows the eyes (Geometry 3D)")
                              : "back to rest");
    }
    if (Trace() && taken) {
        VR_LOG_INFO("eye convergence: %s %s, there %.5f, rest %.5f, now %.5f%s", probe.depth ? "Z" : "G",
                    probe.gazed ? (probe.found ? "found" : probe.flat ? "2D" : "nothing") : "no gaze", probe.value,
                    probe.depth ? probe.rest : geometry.rest,
                    probe.depth ? follower.DepthValue() : sent[0],
                    probe.depth || !probe.found
                        ? ""
                        : (", apart " + std::to_string(flight_disparity * 100.0f) + "%").c_str());
    }
    return follower.DepthValue();
}

void GazeProbe::Start(const CoreFrame& frame) {
    const EC::GazePoint gaze = EC::Gaze();
    const bool depth = mode == EC::Follower::Mode::Depth;
    const bool gazed = EC::On() && gaze.valid;
    if (in_flight || failed || mode == EC::Follower::Mode::None || frame.stereo == depth ||
        !frame.color.image || (depth ? !frame.depth.image : !gazed) || // Geometry 3D's rest is the
        (!EC::On() && follower.AtRest())) {                            // player's: no probe
        return;
    }
    if (!made) {
        made = Make();
        if (!made) {
            failed = true;
            VR_LOG_ERROR("Eye-Tracked Convergence: the probes could not be made");
            return;
        }
    }
    const PixelRect rect = frame.RectOf(Eye::Left);
    const PixelRect right_rect = frame.RectOf(Eye::Right);
    const ScreenImage& right_image = frame.ImageOf(Eye::Right);
    if (rect.Empty() || right_rect.Empty()) {
        return;
    }
    const auto readable = [](const ScreenImage& image, bool depth_aspect) {
        return ReadInPlace(image.layout) ? image.layout
               : depth_aspect            ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                         : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    };
    const bool aspect = depth && IsDepthFormat(frame.depth.format);
    // Binding 0 and 1: the two eyes' pictures; the depth alone in Z-Buffer 3D (both bindings).
    const ScreenImage* sources[2] = {depth ? &frame.depth : &frame.color,
                                     depth ? &frame.depth : &right_image};
    if (sources[0]->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
        sources[1]->layout == VK_IMAGE_LAYOUT_UNDEFINED) {
        return;
    }
    const uint32_t n_sources =
        sources[0]->image == sources[1]->image && sources[0]->layer == sources[1]->layer ? 1 : 2;
    VkDescriptorImageInfo infos[2];
    VkWriteDescriptorSet w[2]{};
    for (uint32_t i = 0; i < 2; i++) {
        const VkImageView view = i < n_sources ? ViewOf(*sources[i], aspect) : infos[0].imageView;
        if (!view) {
            DropViews();
            return;
        }
        infos[i] = {depth ? nearest : linear, view, readable(*sources[i], aspect)};
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[i].pImageInfo = &infos[i];
    }
    vk->vkUpdateDescriptorSets(device, 2, w, 0, nullptr);

    vk->vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk->vkBeginCommandBuffer(cmd, &cbbi);
    VkImageMemoryBarrier before[2]{}, after[2]{};
    uint32_t n_after = 0;
    for (uint32_t i = 0; i < n_sources; i++) {
        VkImageMemoryBarrier& b = before[i];
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = sources[i]->layout;
        b.newLayout = infos[i].imageLayout;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = sources[i]->image;
        b.subresourceRange = {static_cast<VkImageAspectFlags>(aspect ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                     : VK_IMAGE_ASPECT_COLOR_BIT),
                              0, 1, sources[i]->layer, 1};
        if (b.newLayout != b.oldLayout) {
            VkImageMemoryBarrier& a = after[n_after++];
            a = b;
            a.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            a.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            std::swap(a.oldLayout, a.newLayout);
        }
    }
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                             n_sources, before);
    const Target& t = depth ? depth_row : match_row;
    VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpbi.renderPass = render_pass;
    rpbi.framebuffer = t.framebuffer;
    rpbi.renderArea = {{0, 0}, {t.width, 1}};
    vk->vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t.pipeline);
    vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0, 1, &set, 0,
                                nullptr);
    if (depth) {
        // The shift map's own numbers; its middle goes to `map`, the gaze's box to `conv`.
        DepthShiftPush p = DepthShiftPushFor(rect, frame.depth_reversed, frame.depth_linear,
                                             frame.depth_linear, ZBufferSettings{}, -1, 0.0f, 1.0f);
        std::copy(std::begin(p.conv), std::end(p.conv), std::begin(p.map));
        if (gazed) {
            float box[4];
            EC::ProbeRect(gaze.u, gaze.v, EC::kProbeHalf, box);
            for (int i = 0; i < 4; i++) {
                p.conv[i] = i % 2 ? static_cast<float>(rect.y) + box[i] * static_cast<float>(rect.height)
                                  : static_cast<float>(rect.x) + box[i] * static_cast<float>(rect.width);
            }
        }
        vk->vkCmdPushConstants(cmd, pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(p), &p);
    } else {
        MatchPush p{};
        const auto part = [](const PixelRect& r, const ScreenImage& image, float out[4]) {
            out[0] = static_cast<float>(r.x) / static_cast<float>(image.width);
            out[1] = static_cast<float>(r.y) / static_cast<float>(image.height);
            out[2] = static_cast<float>(r.width) / static_cast<float>(image.width);
            out[3] = static_cast<float>(r.height) / static_cast<float>(image.height);
        };
        part(rect, frame.color, p.left);
        part(right_rect, right_image, p.right);
        p.gaze[0] = std::clamp(gaze.u, kMatchHalfU, 1.0f - kMatchHalfU);
        p.gaze[1] = std::clamp(gaze.v, kMatchHalfV, 1.0f - kMatchHalfV);
        p.gaze[2] = kMatchHalfU;
        p.gaze[3] = kMatchHalfV;
        p.range[0] = EC::kMatchRange;
        p.range[1] = static_cast<float>(EC::kMatchSteps);
        vk->vkCmdPushConstants(cmd, pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(p), &p);
    }
    vk->vkCmdDraw(cmd, 3, 1, 0, 0);
    vk->vkCmdEndRenderPass(cmd);
    if (n_after) {
        vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                                 n_after, after);
    }
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {t.width, 1, 1};
    vk->vkCmdCopyImageToBuffer(cmd, t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
    VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    host.buffer = buffer;
    host.size = VK_WHOLE_SIZE;
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0,
                             nullptr, 1, &host, 0, nullptr);
    vk->vkEndCommandBuffer(cmd);

    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vk->vkResetFences(device, 1, &fence);
    const VkResult r = queue_lock->With([&] { return vk->vkQueueSubmit(queue, 1, &si, fence); });
    if (r != VK_SUCCESS) {
        VR_LOG_ERROR("Eye-Tracked Convergence: vkQueueSubmit: %d", static_cast<int>(r));
        DropViews();
        return;
    }
    in_flight = true;
    flight_depth = depth;
    flight_gazed = gazed;
    flight_u = gaze.u;
    flight_v = gaze.v;
    flight_convergence = sent.back(); // the frame was drawn with what the core got two frames ago
}

} // namespace PSXR::VR
