// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// PSXR: Azahar VR's PostProcess (vk_post_process.cpp, fix/super-res-stabilise db2951904): the
// render pass, the curated pipelines, the .slang chain (LoadCustomChain, DrawCustom) and Draw,
// on plain Vulkan (no vulkan.hpp, VMA, DescriptorHeap or Scheduler). Changes for PSXR:
// - each eye's rectangle of the core's image is the source: uv_rect is in pixels and divided by
//   the image's size in the shader (a libretro frame is the top-left part of a larger image);
// - a custom chain first copies the eye's rectangle into an image of its own, so Source and
//   Original are that picture, as RetroArch gives them;
// - both eyes in one command buffer and one submit, with a GPU timestamp pair around them.

#include "vr/post/post_process.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <future>
#include <sstream>
#include <utility>

#include "vr/dynamic_res.h"
#include "vr/log.h"
#include "vr/post/glsl_compile.h"

namespace PSXR::VR::Post {

#define PSXR_POST_FNS(X)                                                                           \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout)                          \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout)           \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets)               \
    X(vkUpdateDescriptorSets) X(vkCreateShaderModule) X(vkDestroyShaderModule)                     \
    X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateFramebuffer) X(vkDestroyFramebuffer)      \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory)        \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory)    \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkMapMemory) X(vkUnmapMemory)                            \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers)                     \
    X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence)         \
    X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkQueueSubmit) X(vkQueueWaitIdle)      \
    X(vkCreateQueryPool) X(vkDestroyQueryPool) X(vkGetQueryPoolResults) X(vkCmdResetQueryPool)     \
    X(vkCmdWriteTimestamp) X(vkCmdPipelineBarrier) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass)   \
    X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdBindVertexBuffers)                      \
    X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw)

struct PostProcess::Fns {
#define PSXR_POST_DECLARE(name) PFN_##name name = nullptr;
    PSXR_POST_FNS(PSXR_POST_DECLARE)
#undef PSXR_POST_DECLARE
};

struct PostProcess::Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
};

struct PostProcess::CustomPass {
    SlangSplitResult meta;
    std::unordered_map<std::string, float> param_map;
    bool filter_linear = true;
    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[kMaxPictures] = {}; ///< per eye, or per slot's layer (DrawLayer)
    VkPipelineLayout pipe_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkBuffer ubo_buf = VK_NULL_HANDLE;
    VkDeviceMemory ubo_mem = VK_NULL_HANDLE;
    uint8_t* ubo_mapped = nullptr;
    std::size_t ubo_size = 0;
    std::size_t ubo_stride = 0;
};

struct PostProcess::CustomChain {
    std::vector<CustomPass> passes;
    VkBuffer quad_vb = VK_NULL_HANDLE;
    VkDeviceMemory quad_mem = VK_NULL_HANDLE;
};

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;

struct BuiltinPush {
    float src_w;
    float src_h;
    float dst_w;
    float dst_h;
    float base_w;
    float base_h;
    float cc_mode;
    float frame_count;
    float strength;
    float curvature;
    float preserve_alpha;
    float flat;
    float uv_left;
    float uv_top;
    float uv_right;
    float uv_bottom;
};

// RetroArch standard fullscreen quad vertex (Position = [0..1, 0..1, 0, 1], TexCoord = [0..1, 0..1]).
struct SlangQuadVertex {
    float pos[4];
    float uv[2];
};

constexpr std::array<SlangQuadVertex, 6> kSlangQuad = {{
    {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
    {{1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
    {{1.0f, 1.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
    {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
    {{1.0f, 1.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
    {{0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
}};

std::string ReadTextFile(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return {};
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool ReadInPlace(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_GENERAL;
}

/// A chain's curvature, by the names the RetroArch CRT shaders give it (CURVATURE, CURVATURE_X,
/// warpX, ...).
bool IsCurvatureParam(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name.find("curvature") != std::string::npos || name.rfind("warp", 0) == 0;
}

std::size_t Idx(PostShaderId id) {
    return static_cast<std::size_t>(id);
}

} // namespace

PostProcess::PostProcess() = default;

PostProcess::~PostProcess() {
    Shutdown();
}

bool PostProcess::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu_,
                       VkDevice device_, uint32_t queue_family_, VkQueue queue_,
                       QueueLock* queue_lock_, bool layers) {
    for_layers = layers;
    device = device_;
    gpu = gpu_;
    queue = queue_;
    queue_family = queue_family_;
    queue_lock = queue_lock_;
    vk = new Fns;
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    bool ok = gdpa != nullptr;
#define PSXR_POST_LOAD(name)                                                                       \
    vk->name = reinterpret_cast<PFN_##name>(gdpa ? gdpa(device, #name) : nullptr);                 \
    if (!vk->name) {                                                                               \
        VR_LOG_ERROR("post: no " #name);                                                           \
        ok = false;                                                                                \
    }
    PSXR_POST_FNS(PSXR_POST_LOAD)
#undef PSXR_POST_LOAD
    auto get_mem = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(instance, "vkGetPhysicalDeviceMemoryProperties"));
    auto get_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        gipa(instance, "vkGetPhysicalDeviceProperties"));
    auto get_queues = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
        gipa(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
    if (!ok || !get_mem || !get_props || !get_queues) {
        VR_LOG_ERROR("post: the shader pass could not be made (functions)");
        delete vk;
        vk = nullptr;
        return false;
    }
    get_mem(gpu, &memory_props);
    VkPhysicalDeviceProperties props{};
    get_props(gpu, &props);
    ubo_align = std::max<VkDeviceSize>(256, props.limits.minUniformBufferOffsetAlignment);
    uint32_t nq = 0;
    get_queues(gpu, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq);
    get_queues(gpu, &nq, qf.data());
    if (queue_family < nq && qf[queue_family].timestampValidBits > 0) {
        timestamp_period = props.limits.timestampPeriod;
    }

    // Azahar's render pass: one RGBA8 attachment, left SHADER_READ_ONLY_OPTIMAL for the next read.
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
                            VK_ACCESS_TRANSFER_WRITE_BIT;
    deps[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1;
    rpci.pAttachments = &attachment;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 2;
    rpci.pDependencies = deps;
    ok &= vk->vkCreateRenderPass(device, &rpci, nullptr, &render_pass) == VK_SUCCESS;

    const auto make_sampler = [&](VkFilter f, VkSampler* out) {
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = f;
        sci.minFilter = f;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = sci.addressModeV = sci.addressModeW =
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxAnisotropy = 1.0f;
        sci.maxLod = 0.0f;
        return vk->vkCreateSampler(device, &sci, nullptr, out) == VK_SUCCESS;
    };
    ok &= make_sampler(VK_FILTER_LINEAR, &linear_sampler);
    ok &= make_sampler(VK_FILTER_NEAREST, &nearest_sampler);

    VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                         VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 1;
    dslci.pBindings = &binding;
    ok &= vk->vkCreateDescriptorSetLayout(device, &dslci, nullptr, &set_layout) == VK_SUCCESS;
    VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(BuiltinPush)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &set_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &range;
    ok &= vk->vkCreatePipelineLayout(device, &plci, nullptr, &layout) == VK_SUCCESS;
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 4;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &size;
    ok &= vk->vkCreateDescriptorPool(device, &dpci, nullptr, &pool) == VK_SUCCESS;
    if (ok) {
        const VkDescriptorSetLayout layouts[4] = {set_layout, set_layout, set_layout, set_layout};
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 4;
        dsai.pSetLayouts = layouts;
        ok &= vk->vkAllocateDescriptorSets(device, &dsai, sets) == VK_SUCCESS;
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
    if (!for_layers) spv_thread = std::thread([this] {
        const auto start = std::chrono::steady_clock::now();
        spv_vert = CompileGLSL(BuiltinVertSource(), ShaderStage::Vertex);
        using enum PostShaderId;
        for (PostShaderId id : {Off, DotMatrix, Lcd3x, ZfastLcd, CrtPi, ZfastCrt, CrtGeom}) {
            spv_frags[Idx(id)] = CompileGLSL(BuiltinFragSource(id), ShaderStage::Fragment);
        }
        spv_ready.store(true, std::memory_order_release);
        VR_LOG_INFO("post: curated shaders compiled (%.0f ms, own thread)",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                        .count());
    });
    for (int e = 0; e < 2; e++) {
        eyes[e] = std::make_unique<Image>();
        copies[e] = std::make_unique<Image>();
        ping[e] = std::make_unique<Image>();
    }
    if (!ok) {
        VR_LOG_ERROR("post: the shader pass could not be made");
    }
    return ok;
}

void PostProcess::Shutdown() {
    if (spv_thread.joinable()) {
        spv_thread.join();
    }
    if (custom_pending.valid()) {
        custom_pending.wait();
    }
    if (!vk) {
        return;
    }
    if (device) {
        Idle();
        FreeChain(std::exchange(custom_chain, nullptr)); // after Idle
        for (int e = 0; e < 2; e++) {
            for (auto* img : {eyes[e].get(), copies[e].get(), ping[e].get()}) {
                if (img) {
                    DestroyImage(*img);
                }
            }
        }
        for (std::size_t i = 0; i < builtin_pipelines.size(); i++) {
            vk->vkDestroyPipeline(device, builtin_pipelines[i], nullptr);
            vk->vkDestroyShaderModule(device, builtin_frags[i], nullptr);
        }
        builtin_pipelines.fill(VK_NULL_HANDLE);
        builtin_frags.fill(VK_NULL_HANDLE);
        vk->vkDestroyShaderModule(device, builtin_vert, nullptr);
        vk->vkDestroyQueryPool(device, timestamps, nullptr);
        vk->vkDestroyFence(device, fence, nullptr);
        vk->vkDestroyCommandPool(device, command_pool, nullptr);
        vk->vkDestroyDescriptorPool(device, pool, nullptr);
        vk->vkDestroyPipelineLayout(device, layout, nullptr);
        vk->vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
        vk->vkDestroySampler(device, linear_sampler, nullptr);
        vk->vkDestroySampler(device, nearest_sampler, nullptr);
        vk->vkDestroyRenderPass(device, render_pass, nullptr);
    }
    delete vk;
    vk = nullptr;
    device = VK_NULL_HANDLE;
}

// ---- resources ----

bool PostProcess::MakeImage(Image& img, uint32_t width, uint32_t height) {
    DestroyImage(img);
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = kFormat;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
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
    img.width = width;
    img.height = height;
    return true;
}

void PostProcess::DestroyImage(Image& img) {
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

bool PostProcess::MakeBuffer(VkBufferUsageFlags usage, VkDeviceSize size, VkBuffer* buffer,
                             VkDeviceMemory* memory, void** mapped) {
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = usage;
    if (vk->vkCreateBuffer(device, &bci, nullptr, buffer) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vk->vkGetBufferMemoryRequirements(device, *buffer, &req);
    const VkMemoryPropertyFlags want =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < memory_props.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (memory_props.memoryTypes[i].propertyFlags & want) == want) {
            type = i;
            break;
        }
    }
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vk->vkAllocateMemory(device, &mai, nullptr, memory) != VK_SUCCESS) {
        vk->vkDestroyBuffer(device, *buffer, nullptr);
        *buffer = VK_NULL_HANDLE;
        return false;
    }
    vk->vkBindBufferMemory(device, *buffer, *memory, 0);
    return vk->vkMapMemory(device, *memory, 0, VK_WHOLE_SIZE, 0, mapped) == VK_SUCCESS;
}

VkShaderModule PostProcess::Module(const std::vector<uint32_t>& spv) {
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

VkPipeline PostProcess::MakePipeline(VkShaderModule vert, VkShaderModule frag,
                                     VkPipelineLayout pipe_layout, bool vertex_input) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";
    const VkVertexInputBindingDescription vbind{0, sizeof(SlangQuadVertex),
                                                VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription vattrs[2] = {
        {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, 16},
    };
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (vertex_input) {
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &vbind;
        vi.vertexAttributeDescriptionCount = 2;
        vi.pVertexAttributeDescriptions = vattrs;
    }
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
    rs.frontFace = vertex_input ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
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
    gpci.layout = pipe_layout;
    gpci.renderPass = render_pass;
    VkPipeline p = VK_NULL_HANDLE;
    if (vk->vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpci, nullptr, &p) !=
        VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return p;
}

VkPipeline PostProcess::BuiltinPipeline(PostShaderId shader) {
    const std::size_t index = Idx(shader);
    if (index >= builtin_pipelines.size() || builtin_failed[index]) {
        return VK_NULL_HANDLE;
    }
    if (builtin_pipelines[index]) {
        return builtin_pipelines[index];
    }
    // PSXR: the GLSL is compiled on its own thread from Init (glslang takes ~30-130 ms a shader on
    // the desktop, which the core's thread must not wait for); until then the picture is shown
    // as it is.
    if (!spv_ready.load(std::memory_order_acquire)) {
        return VK_NULL_HANDLE;
    }
    const auto start = std::chrono::steady_clock::now();
    if (!builtin_vert) {
        builtin_vert = Module(spv_vert);
    }
    builtin_frags[index] = Module(spv_frags[index]);
    if (builtin_vert && builtin_frags[index]) {
        builtin_pipelines[index] = MakePipeline(builtin_vert, builtin_frags[index], layout, false);
    }
    if (!builtin_pipelines[index]) {
        VR_LOG_ERROR("post: the %s pipeline could not be made", ShaderLabel(shader));
        builtin_failed[index] = true;
        return VK_NULL_HANDLE;
    }
    VR_LOG_INFO("post: %s ready (%.1f ms for the pipeline)", ShaderLabel(shader),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count());
    return builtin_pipelines[index];
}

void PostProcess::FreeChain(CustomChain* chain) {
    if (!chain) {
        return;
    }
    for (CustomPass& p : chain->passes) {
        vk->vkDestroyPipeline(device, p.pipeline, nullptr);
        vk->vkDestroyPipelineLayout(device, p.pipe_layout, nullptr);
        vk->vkDestroyDescriptorPool(device, p.pool, nullptr);
        vk->vkDestroyDescriptorSetLayout(device, p.set_layout, nullptr);
        vk->vkDestroyShaderModule(device, p.vert, nullptr);
        vk->vkDestroyShaderModule(device, p.frag, nullptr);
        if (p.ubo_buf) {
            vk->vkDestroyBuffer(device, p.ubo_buf, nullptr);
            vk->vkFreeMemory(device, p.ubo_mem, nullptr);
        }
    }
    if (chain->quad_vb) {
        vk->vkDestroyBuffer(device, chain->quad_vb, nullptr);
        vk->vkFreeMemory(device, chain->quad_mem, nullptr);
    }
    delete chain;
}

// PSXR: the CPU half of Azahar's LoadCustomChain (read, split, glslang), on a thread of its own.
PostProcess::CompiledChain PostProcess::CompileChain(const std::filesystem::path& path) {
    CompiledChain out;
    const SlangPresetSpec preset = ParseSlangPresetFile(path);
    if (preset.passes.empty()) {
        VR_LOG_WARNING("post: no shader passes found in %s", path.string().c_str());
        return out;
    }
    for (const SlangPassSpec& pass_spec : preset.passes) {
        const std::filesystem::path sp = pass_spec.shader_path;
        const std::string src = ReadTextFile(sp);
        if (src.empty()) {
            VR_LOG_WARNING("post: could not read %s", pass_spec.shader_path.c_str());
            return {};
        }
        CompiledPass pass;
        pass.filter_linear = pass_spec.filter_linear;
        pass.meta = SplitSlangSource(src, preset.param_overrides);
        std::string err;
        const std::string inc_dir = sp.parent_path().string();
        pass.vert = CompileGLSLWithInclude(pass.meta.vertex_glsl, ShaderStage::Vertex, inc_dir, &err);
        pass.frag =
            CompileGLSLWithInclude(pass.meta.fragment_glsl, ShaderStage::Fragment, inc_dir, &err);
        if (pass.vert.empty() || pass.frag.empty()) {
            VR_LOG_WARNING("post: failed to compile %s", pass_spec.shader_path.c_str());
            return {};
        }
        out.passes.push_back(std::move(pass));
    }
    out.ok = true;
    return out;
}

bool PostProcess::LoadCustomChain(const std::filesystem::path& path) {
    if (path != loaded_custom_path) {
        loaded_custom_path = path;
        custom_failed = false;
        if (custom_chain) {
            Idle();
            if (for_layers) { // the slots' submits aren't this class's
                queue_lock->With([&] { return vk->vkQueueWaitIdle(queue); });
            }
            FreeChain(std::exchange(custom_chain, nullptr));
        }
        if (path.empty()) {
            custom_failed = true;
            return false;
        }
        // A compile still running for another file is waited for here (rare: a new pick while
        // the last one compiles).
        custom_pending = std::async(std::launch::async, &PostProcess::CompileChain, path);
        return false;
    }
    if (custom_failed || custom_chain) {
        return !custom_failed && custom_chain != nullptr;
    }
    if (!custom_pending.valid() ||
        custom_pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return false; // the picture as it is until the chain is compiled
    }
    CompiledChain compiled = custom_pending.get();
    if (!compiled.ok) {
        custom_failed = true;
        return false;
    }

    // The chain's Vulkan objects go with it (a failed load drops the half-made chain).
    struct ChainDeleter {
        PostProcess* self;
        void operator()(CustomChain* chain) const {
            self->FreeChain(chain);
        }
    };
    std::unique_ptr<CustomChain, ChainDeleter> chain{new CustomChain, ChainDeleter{this}};

    // Create shared fullscreen quad vertex buffer
    {
        void* mapped = nullptr;
        if (!MakeBuffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, sizeof(kSlangQuad), &chain->quad_vb,
                        &chain->quad_mem, &mapped)) {
            custom_failed = true;
            return false;
        }
        std::memcpy(mapped, kSlangQuad.data(), sizeof(kSlangQuad));
    }

    for (CompiledPass& compiled_pass : compiled.passes) {
        chain->passes.emplace_back();
        CustomPass& pass = chain->passes.back();
        pass.filter_linear = compiled_pass.filter_linear;
        for (const auto& [k, v] : compiled_pass.meta.params) {
            // In the Diorama the layers are flat pictures at their own places: a chain that bends its
            // picture would move the colours away from the layer's own edges.
            pass.param_map[k] = for_layers && IsCurvatureParam(k) ? 0.0f : v;
        }
        pass.meta = std::move(compiled_pass.meta);
        pass.vert = Module(compiled_pass.vert);
        pass.frag = Module(compiled_pass.frag);
        if (!pass.vert || !pass.frag) {
            custom_failed = true;
            return false;
        }

        std::vector<VkDescriptorSetLayoutBinding> bindings;
        if (pass.meta.has_ubo) {
            bindings.push_back({pass.meta.ubo_binding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                nullptr});
        }
        bindings.push_back({pass.meta.source_binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                            1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
        if (pass.meta.original_binding != pass.meta.source_binding) {
            bindings.push_back({pass.meta.original_binding,
                                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
        }
        VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dslci.bindingCount = static_cast<uint32_t>(bindings.size());
        dslci.pBindings = bindings.data();
        if (vk->vkCreateDescriptorSetLayout(device, &dslci, nullptr, &pass.set_layout) !=
            VK_SUCCESS) {
            custom_failed = true;
            return false;
        }
        const uint32_t pictures = for_layers ? kMaxPictures : 2;
        const VkDescriptorPoolSize sizes[2] = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * pictures},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, pictures}};
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = pictures;
        dpci.poolSizeCount = 2;
        dpci.pPoolSizes = sizes;
        std::array<VkDescriptorSetLayout, kMaxPictures> set_layouts;
        set_layouts.fill(pass.set_layout);
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorSetCount = pictures;
        dsai.pSetLayouts = set_layouts.data();
        if (vk->vkCreateDescriptorPool(device, &dpci, nullptr, &pass.pool) != VK_SUCCESS ||
            (dsai.descriptorPool = pass.pool,
             vk->vkAllocateDescriptorSets(device, &dsai, pass.sets) != VK_SUCCESS)) {
            custom_failed = true;
            return false;
        }

        VkPushConstantRange pc_range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                     128};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &pass.set_layout;
        plci.pushConstantRangeCount = pass.meta.has_push ? 1u : 0u;
        plci.pPushConstantRanges = pass.meta.has_push ? &pc_range : nullptr;
        if (vk->vkCreatePipelineLayout(device, &plci, nullptr, &pass.pipe_layout) != VK_SUCCESS) {
            custom_failed = true;
            return false;
        }
        pass.pipeline = MakePipeline(pass.vert, pass.frag, pass.pipe_layout, true);
        if (!pass.pipeline) {
            custom_failed = true;
            return false;
        }

        if (pass.meta.has_ubo) {
            pass.ubo_size = 512;
            pass.ubo_stride = ((pass.ubo_size + ubo_align - 1) / ubo_align) * ubo_align;
            void* mapped = nullptr;
            if (!MakeBuffer(VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, pass.ubo_stride * pictures, &pass.ubo_buf,
                            &pass.ubo_mem, &mapped)) {
                custom_failed = true;
                return false;
            }
            pass.ubo_mapped = static_cast<uint8_t*>(mapped);
        }
    }

    VR_LOG_INFO("post: loaded custom shader %s (%zu pass%s)", loaded_custom_path.string().c_str(),
                chain->passes.size(), chain->passes.size() == 1 ? "" : "es");
    custom_chain = chain.release();
    return true;
}

// ---- the frame ----

VkImageView PostProcess::SourceView(const ScreenImage& image) {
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

void PostProcess::FreeFrameViews() {
    for (VkImageView v : frame_views) {
        vk->vkDestroyImageView(device, v, nullptr);
    }
    frame_views.clear();
}

bool PostProcess::Wait() {
    if (!in_flight) {
        return true;
    }
    const VkResult r = vk->vkWaitForFences(device, 1, &fence, VK_TRUE, 2'000'000'000ull);
    if (r != VK_SUCCESS) {
        VR_LOG_ERROR("post: the shader pass did not finish (%d)", static_cast<int>(r));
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

void PostProcess::Idle() {
    if (!vk || !device) {
        return;
    }
    Wait();
    FreeFrameViews();
}

double PostProcess::TakeGpuMs() {
    if (gpu_ms_count == 0) {
        return -1.0;
    }
    const double ms = gpu_ms_sum / gpu_ms_count;
    gpu_ms_sum = 0.0;
    gpu_ms_count = 0;
    return ms;
}

std::pair<uint32_t, uint32_t> PostProcess::OutputSize(const PostParams& params, uint32_t src_w,
                                                      uint32_t src_h, uint32_t scale) {
    scale = std::max(1u, scale);
    return PostOutputSizeWhole(src_w / scale, src_h / scale, src_w, src_h, params.shader);
}

bool PostProcess::EnsureTargets(uint32_t width, uint32_t height, uint32_t src_w, uint32_t src_h,
                                bool custom) {
    const bool eyes_ok = eyes[0]->width == width && eyes[0]->height == height &&
                         eyes[1]->width == width && eyes[1]->height == height;
    const bool copies_ok = !custom || (copies[0]->width == src_w && copies[0]->height == src_h &&
                                       copies[1]->width == src_w && copies[1]->height == src_h &&
                                       ping[0]->width == width && ping[0]->height == height);
    if (eyes_ok && copies_ok) {
        return true;
    }
    // The screen pass may still read the old ones (its fence is the release thread's): the queue
    // goes idle first. Only when the size or the shader kind changes.
    queue_lock->With([&] { return vk->vkQueueWaitIdle(queue); });
    bool ok = true;
    for (int e = 0; e < 2 && !eyes_ok; e++) {
        ok &= MakeImage(*eyes[e], width, height);
    }
    for (int e = 0; e < 2 && !copies_ok; e++) {
        ok &= MakeImage(*copies[e], src_w, src_h);
        ok &= MakeImage(*ping[e], width, height);
    }
    if (!ok) {
        VR_LOG_ERROR("post: no %ux%u targets", width, height);
        for (int e = 0; e < 2; e++) {
            DestroyImage(*eyes[e]);
            DestroyImage(*copies[e]);
            DestroyImage(*ping[e]);
        }
    } else {
        VR_LOG_INFO("post: targets %ux%u per eye%s", width, height, custom ? " (custom)" : "");
    }
    return ok;
}

void PostProcess::BeginPass(VkCommandBuffer into, VkFramebuffer fb, uint32_t w, uint32_t h) {
    VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpbi.renderPass = render_pass;
    rpbi.framebuffer = fb;
    rpbi.renderArea = {{0, 0}, {w, h}};
    vk->vkCmdBeginRenderPass(into, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
    const VkRect2D area{{0, 0}, {w, h}};
    vk->vkCmdSetViewport(into, 0, 1, &vp);
    vk->vkCmdSetScissor(into, 0, 1, &area);
}

void PostProcess::DrawChain(VkCommandBuffer into, uint32_t set, VkImageView original,
                            uint32_t src_w, uint32_t src_h, VkFramebuffer out, uint32_t dst_w,
                            uint32_t dst_h) {
    const auto write_sampler = [&](VkDescriptorSet ds, uint32_t binding, VkImageView view,
                                   VkSampler sampler, VkImageLayout lay) {
        VkDescriptorImageInfo dii{sampler, view, lay};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = ds;
        w.dstBinding = binding;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &dii;
        vk->vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
    };
    // Azahar's DrawCustom: each pass into the next ping-pong target, the last into the eye's.
    const std::size_t n = custom_chain->passes.size();
    const std::array<float, 4> orig_sz{static_cast<float>(src_w), static_cast<float>(src_h),
                                       1.0f / std::max(1.0f, static_cast<float>(src_w)),
                                       1.0f / std::max(1.0f, static_cast<float>(src_h))};
    const std::array<float, 4> out_sz{static_cast<float>(dst_w), static_cast<float>(dst_h),
                                      1.0f / std::max(1.0f, static_cast<float>(dst_w)),
                                      1.0f / std::max(1.0f, static_cast<float>(dst_h))};
    VkImageView cur_src = original;
    uint32_t cur_w = src_w;
    uint32_t cur_h = src_h;
    std::vector<uint8_t> pack_scratch;
    pack_scratch.reserve(512);
    for (std::size_t i = 0; i < n; ++i) {
        CustomPass& pass = custom_chain->passes[i];
        const bool last = (i + 1 == n);
        const VkFramebuffer dst = last ? out : ping[i & 1]->framebuffer;
        const std::array<float, 4> s_sz{static_cast<float>(cur_w), static_cast<float>(cur_h),
                                        1.0f / std::max(1.0f, static_cast<float>(cur_w)),
                                        1.0f / std::max(1.0f, static_cast<float>(cur_h))};
        const VkDescriptorSet ds = pass.sets[set];
        if (pass.meta.has_ubo && pass.ubo_mapped) {
            PackSlangMembers(pass.meta.ubo_members, pass.param_map, s_sz, orig_sz, out_sz,
                             frame_count, pack_scratch);
            const std::size_t slot_off = static_cast<std::size_t>(set) * pass.ubo_stride;
            uint8_t* dst_ptr = pass.ubo_mapped + slot_off;
            std::memset(dst_ptr, 0, pass.ubo_size);
            std::memcpy(dst_ptr, pack_scratch.data(),
                        std::min(pack_scratch.size(), pass.ubo_size));
            VkDescriptorBufferInfo dbi{pass.ubo_buf, slot_off, pass.ubo_size};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = ds;
            w.dstBinding = pass.meta.ubo_binding;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            w.pBufferInfo = &dbi;
            vk->vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
        }
        std::array<uint8_t, 128> pc_fixed{};
        if (pass.meta.has_push) {
            PackSlangMembers(pass.meta.push_members, pass.param_map, s_sz, orig_sz, out_sz,
                             frame_count, pack_scratch);
            std::memcpy(pc_fixed.data(), pack_scratch.data(),
                        std::min(pack_scratch.size(), pc_fixed.size()));
        }
        const VkSampler samp = pass.filter_linear ? linear_sampler : nearest_sampler;
        write_sampler(ds, pass.meta.source_binding, cur_src, samp,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (pass.meta.original_binding != pass.meta.source_binding) {
            write_sampler(ds, pass.meta.original_binding, original, samp,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        BeginPass(into, dst, dst_w, dst_h);
        vk->vkCmdBindPipeline(into, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.pipeline);
        vk->vkCmdBindDescriptorSets(into, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.pipe_layout, 0,
                                    1, &ds, 0, nullptr);
        if (pass.meta.has_push) {
            vk->vkCmdPushConstants(into, pass.pipe_layout,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, static_cast<uint32_t>(pc_fixed.size()), pc_fixed.data());
        }
        const VkDeviceSize off = 0;
        vk->vkCmdBindVertexBuffers(into, 0, 1, &custom_chain->quad_vb, &off);
        vk->vkCmdDraw(into, 6, 1, 0, 0);
        vk->vkCmdEndRenderPass(into);
        if (!last) {
            cur_src = ping[i & 1]->view;
            cur_w = dst_w;
            cur_h = dst_h;
        }
    }
}

// ---- PSXR diorama: Shader Custom on the layers ----

VkFramebuffer PostProcess::MakeLayerFramebuffer(VkImageView view, uint32_t width, uint32_t height) {
    VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbci.renderPass = render_pass;
    fbci.attachmentCount = 1;
    fbci.pAttachments = &view;
    fbci.width = width;
    fbci.height = height;
    fbci.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    return vk->vkCreateFramebuffer(device, &fbci, nullptr, &fb) == VK_SUCCESS ? fb : VK_NULL_HANDLE;
}

bool PostProcess::LayerChainReady(const std::filesystem::path& custom, uint32_t width,
                                  uint32_t height) {
    if (!vk || !LoadCustomChain(custom)) {
        return false;
    }
    if (ping[0]->width != width || ping[0]->height != height) {
        // The slots' submits may still draw to the old ones.
        queue_lock->With([&] { return vk->vkQueueWaitIdle(queue); });
        for (auto& p : ping) {
            if (!MakeImage(*p, width, height)) {
                VR_LOG_ERROR("post: no %ux%u targets for the layers", width, height);
                return false;
            }
        }
    }
    frame_count++;
    return true;
}

void PostProcess::DrawLayer(VkCommandBuffer into, uint32_t picture, VkImageView source,
                            uint32_t src_w, uint32_t src_h, VkFramebuffer out) {
    if (custom_chain && picture < kMaxPictures) {
        DrawChain(into, picture, source, src_w, src_h, out, ping[0]->width, ping[0]->height);
    }
}

bool PostProcess::Apply(const CoreFrame& in, const PostParams& params, CoreFrame* out) {
    if (!vk || params.shader == PostShaderId::Off || !in.HasPicture() ||
        in.color.image == VK_NULL_HANDLE) {
        return false;
    }
    const bool custom = params.shader == PostShaderId::Custom;
    if (custom && !LoadCustomChain(params.custom)) {
        return false; // Azahar: a custom shader that failed shows the raw picture
    }
    const VkPipeline builtin = custom ? VK_NULL_HANDLE : BuiltinPipeline(params.shader);
    if (!custom && !builtin) {
        return false;
    }
    // The last frame's work and views are done with.
    Idle();

    const bool stereo = in.stereo && !in.eye_rect[1].Empty();
    const int n_eyes = stereo ? 2 : 1;
    const ScreenImage* sources[2] = {&in.ImageOf(Eye::Left), &in.ImageOf(Eye::Right)};
    PixelRect rects[2] = {in.RectOf(Eye::Left), in.RectOf(Eye::Right)};
    // One size for both eyes (the same pattern in each).
    const uint32_t src_w = std::max(rects[0].width, stereo ? rects[1].width : 0u);
    const uint32_t src_h = std::max(rects[0].height, stereo ? rects[1].height : 0u);
    const uint32_t scale = std::max(1u, sources[0]->scale);
    const uint32_t base_w = std::max(1u, src_w / scale);
    const uint32_t base_h = std::max(1u, src_h / scale);
    const auto [dst_w, dst_h] = PostOutputSizeWhole(base_w, base_h, src_w, src_h, params.shader);
    if (!EnsureTargets(dst_w, dst_h, src_w, src_h, custom)) {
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

    // The core's images (as the screen pass): its writes before our reads; another layout is
    // moved to SHADER_READ_ONLY_OPTIMAL and back afterwards.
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
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = src.layout;
        b.newLayout = read_layout[e];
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

    frame_count++;
    for (int e = 0; e < n_eyes; e++) {
        const PixelRect& r = rects[e];
        // Azahar's uv_rect, in the source's pixels here (the shader divides by its size).
        BuiltinPush push{};
        push.src_w = static_cast<float>(src_w);
        push.src_h = static_cast<float>(src_h);
        push.base_w = static_cast<float>(base_w);
        push.base_h = static_cast<float>(base_h);
        push.frame_count = static_cast<float>(frame_count);
        push.strength = std::clamp(params.strength, 0.0f, 1.0f);
        push.curvature = params.flat ? 0.0f : std::clamp(params.curvature, 0.0f, 1.0f);
        push.flat = params.flat ? 1.0f : 0.0f;
        push.uv_left = static_cast<float>(r.x);
        push.uv_top = static_cast<float>(r.y);
        push.uv_right = static_cast<float>(r.x + static_cast<int32_t>(r.width));
        push.uv_bottom = static_cast<float>(r.y + static_cast<int32_t>(r.height));

        const auto write_sampler = [&](VkDescriptorSet set, uint32_t binding, VkImageView view,
                                       VkSampler sampler, VkImageLayout lay) {
            VkDescriptorImageInfo dii{sampler, view, lay};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set;
            w.dstBinding = binding;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo = &dii;
            vk->vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
        };

        if (!custom) {
            push.dst_w = static_cast<float>(dst_w);
            push.dst_h = static_cast<float>(dst_h);
            write_sampler(sets[e], 0, views[e],
                          BuiltinFilterLinear(params.shader) ? linear_sampler : nearest_sampler,
                          read_layout[e]);
            BeginPass(cmd, eyes[e]->framebuffer, dst_w, dst_h);
            vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, builtin);
            vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1,
                                        &sets[e], 0, nullptr);
            vk->vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                                   &push);
            vk->vkCmdDraw(cmd, 3, 1, 0, 0);
            vk->vkCmdEndRenderPass(cmd);
            continue;
        }

        // Custom: the eye's picture into an image of its own (the plain copy pass, 1:1).
        const VkPipeline copy = BuiltinPipeline(PostShaderId::Off);
        if (!copy) {
            vk->vkEndCommandBuffer(cmd);
            timed = false;
            return false;
        }
        push.dst_w = static_cast<float>(src_w);
        push.dst_h = static_cast<float>(src_h);
        push.strength = 1.0f;
        write_sampler(sets[2 + e], 0, views[e], nearest_sampler, read_layout[e]);
        BeginPass(cmd, copies[e]->framebuffer, src_w, src_h);
        vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, copy);
        vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1,
                                    &sets[2 + e], 0, nullptr);
        vk->vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
        vk->vkCmdDraw(cmd, 3, 1, 0, 0);
        vk->vkCmdEndRenderPass(cmd);

        DrawChain(cmd, static_cast<uint32_t>(e), copies[e]->view, src_w, src_h,
                  eyes[e]->framebuffer, dst_w, dst_h);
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
        VR_LOG_ERROR("post: vkQueueSubmit: %d", static_cast<int>(r));
        timed = false;
        return false;
    }
    in_flight = true;

    // The frame the screen pass shows: this pass's images, one per eye.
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
        img.scale = std::max(1u, dst_h / base_h);
        out->eye_rect[e] = {0, 0, dst_w, dst_h};
    }
    if (!stereo) {
        out->eye_rect[1] = {};
    }
    return true;
}

} // namespace PSXR::VR::Post
