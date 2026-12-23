// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/diorama/layer_intake.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "vr/diorama/diorama_spv.h"
#include "vr/log.h"
#include "vr/platform.h"
#include "vr/stereo/immersive_resolution.h"
#include "vr/test_gpu.h"

namespace PSXR::VR::Diorama {
namespace {

constexpr VkFormat kUnorm = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kSrgb = VK_FORMAT_R8G8B8A8_SRGB;

struct FillPush {
    float depth[8];
    uint32_t info[4];
    uint32_t mask_info[4];
    uint32_t scale[4];
};
static_assert(sizeof(FillPush) == 80);

bool IsSrgb(VkFormat format) {
    return format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB ||
           format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

bool ReadInPlace(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_GENERAL;
}

/// The array's pixels per console pixel: its height is the console's lines (224..272 on PS1,
/// PSP's 272, PS2's 224..512) times the pass's scale. Shadows are offset and Extruded's walls are
/// built in console pixels (Azahar: native GBA pixels).
uint32_t ConsolePixelStep(uint32_t height) {
    return std::max<uint32_t>(1, height / 224);
}

} // namespace

LayerIntake::~LayerIntake() {
    Shutdown();
}

bool LayerIntake::Init(const Vk& vk_, QueueLock* queue_lock_, PFN_vkGetInstanceProcAddr gipa) {
    vk = &vk_;
    static_assert(kSlots <= LayerShader::kSlots);
    shader.Init(vk_, queue_lock_, gipa);
    queue_lock = queue_lock_;
    const VkDevice d = vk->device;

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vk->vkCreateSampler(d, &sci, nullptr, &sampler) != VK_SUCCESS) {
        return false;
    }
    VkDescriptorSetLayoutBinding b[3]{};
    b[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    b[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    b[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 3;
    dl.pBindings = b;
    if (vk->vkCreateDescriptorSetLayout(d, &dl, nullptr, &set_layout) != VK_SUCCESS) {
        return false;
    }
    VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSlots},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSlots},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSlots}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kSlots;
    dp.poolSizeCount = 3;
    dp.pPoolSizes = sizes;
    if (vk->vkCreateDescriptorPool(d, &dp, nullptr, &pool) != VK_SUCCESS) {
        return false;
    }
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(FillPush)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &set_layout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &range;
    if (vk->vkCreatePipelineLayout(d, &pl, nullptr, &pipeline_layout) != VK_SUCCESS) {
        return false;
    }
    const VkShaderModule comp =
        vk->Module(Spv::kFillHiddenComp, sizeof(Spv::kFillHiddenComp));
    if (!comp) {
        return false;
    }
    VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cp.stage.module = comp;
    cp.stage.pName = "main";
    cp.layout = pipeline_layout;
    const VkResult r = vk->vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &cp, nullptr, &pipeline);
    vk->vkDestroyShaderModule(d, comp, nullptr);
    if (r != VK_SUCCESS) {
        return false;
    }
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = vk->queue_family;
    if (vk->vkCreateCommandPool(d, &cpi, nullptr, &command_pool) != VK_SUCCESS) {
        return false;
    }
    if (vk->timestamp_ns > 0.0f) {
        VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        q.queryType = VK_QUERY_TYPE_TIMESTAMP;
        q.queryCount = 2 * kSlots;
        vk->vkCreateQueryPool(d, &q, nullptr, &queries);
    }
    for (Slot& s : slots) {
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = pool;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &set_layout;
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool = command_pool;
        ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ca.commandBufferCount = 1;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vk->vkAllocateDescriptorSets(d, &da, &s.set) != VK_SUCCESS ||
            vk->vkAllocateCommandBuffers(d, &ca, &s.cmd) != VK_SUCCESS ||
            vk->vkCreateFence(d, &fi, nullptr, &s.fence) != VK_SUCCESS) {
            return false;
        }
    }
    const char* env = std::getenv("PSXR_DIORAMA_FILL");
    fill = !(env && env[0] == '0');
    const char* full = std::getenv("PSXR_DIORAMA_FULL"); // the picture's resolution, to compare
    native = !(full && full[0] == '1');
    VR_LOG_INFO("diorama: layer intake ready (FillHidden %s)", fill ? "on" : "off");
    return true;
}

void LayerIntake::Shutdown() {
    if (!vk || !vk->device) {
        return;
    }
    const VkDevice d = vk->device;
    for (Slot& s : slots) {
        if (s.submitted) {
            vk->vkWaitForFences(d, 1, &s.fence, VK_TRUE, UINT64_MAX);
            s.submitted = false;
        }
    }
    FreeCoreViews();
    shader.Shutdown();
    for (Slot& s : slots) {
        FreeSlot(s);
        if (s.fence) {
            vk->vkDestroyFence(d, s.fence, nullptr);
        }
        s = Slot{};
    }
    if (queries) {
        vk->vkDestroyQueryPool(d, queries, nullptr);
    }
    if (command_pool) {
        vk->vkDestroyCommandPool(d, command_pool, nullptr);
    }
    if (pipeline) {
        vk->vkDestroyPipeline(d, pipeline, nullptr);
    }
    if (pipeline_layout) {
        vk->vkDestroyPipelineLayout(d, pipeline_layout, nullptr);
    }
    if (pool) {
        vk->vkDestroyDescriptorPool(d, pool, nullptr);
    }
    if (set_layout) {
        vk->vkDestroyDescriptorSetLayout(d, set_layout, nullptr);
    }
    if (sampler) {
        vk->vkDestroySampler(d, sampler, nullptr);
    }
    queries = VK_NULL_HANDLE;
    command_pool = VK_NULL_HANDLE;
    pipeline = VK_NULL_HANDLE;
    pipeline_layout = VK_NULL_HANDLE;
    pool = VK_NULL_HANDLE;
    set_layout = VK_NULL_HANDLE;
    sampler = VK_NULL_HANDLE;
    ring.Reset();
    vk = nullptr;
}

bool LayerIntake::MakeSlot(Slot& s, uint32_t width, uint32_t height) {
    FreeSlot(s);
    const VkDevice d = vk->device;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = kUnorm;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = CoreLayers::kMaxLayers;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // the GPU test reads it back
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vk->vkCreateImage(d, &ici, nullptr, &s.image) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vk->vkGetImageMemoryRequirements(d, s.image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk->FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vk->vkAllocateMemory(d, &mai, nullptr, &s.memory) != VK_SUCCESS) {
        FreeSlot(s);
        return false;
    }
    vk->vkBindImageMemory(d, s.image, s.memory, 0);
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = s.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vci.format = kUnorm;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, CoreLayers::kMaxLayers};
    if (vk->vkCreateImageView(d, &vci, nullptr, &s.storage_view) != VK_SUCCESS) {
        FreeSlot(s);
        return false;
    }
    // The sRGB view is only sampled.
    VkImageViewUsageCreateInfo usage{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
    usage.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    vci.pNext = &usage;
    vci.format = kSrgb;
    if (vk->vkCreateImageView(d, &vci, nullptr, &s.srgb_view) != VK_SUCCESS) {
        FreeSlot(s);
        return false;
    }
    s.width = width;
    s.height = height;
    s.mask_step = ConsolePixelStep(height);
    s.mask_w = (width + s.mask_step - 1) / s.mask_step;
    s.mask_h = (height + s.mask_step - 1) / s.mask_step;
    s.mask_words = (s.mask_w * s.mask_h + 3) / 4;
    // Read by the CPU: cached memory where there is some (uncached, write-combined memory reads
    // byte by byte took 40 ms a stack on the desktop's GPU), else any host-visible.
    // One word more: the pass's count of blocks of more than one colour.
    const VkDeviceSize mask_bytes = (VkDeviceSize{DetailWord(s)} + 1) * 4;
    const VkBufferUsageFlags mask_usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (!vk->MakeBuffer(mask_bytes,
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &s.mask_gpu, &s.mask_gpu_memory,
                        nullptr)) {
        FreeSlot(s);
        return false;
    }
    if (!vk->MakeBuffer(mask_bytes, mask_usage,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                            VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                        &s.mask, &s.mask_memory, &s.mask_mapped) &&
        !vk->MakeBuffer(mask_bytes, mask_usage,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                        &s.mask, &s.mask_memory, &s.mask_mapped)) {
        FreeSlot(s);
        return false;
    }
    s.generation++;
    s.stack_serial = 0;
    return true;
}

void LayerIntake::FreeSlot(Slot& s) {
    const VkDevice d = vk->device;
    if (s.srgb_view) {
        vk->vkDestroyImageView(d, s.srgb_view, nullptr);
    }
    if (s.storage_view) {
        vk->vkDestroyImageView(d, s.storage_view, nullptr);
    }
    if (s.image) {
        vk->vkDestroyImage(d, s.image, nullptr);
    }
    if (s.memory) {
        vk->vkFreeMemory(d, s.memory, nullptr);
    }
    vk->FreeBuffer(&s.mask_gpu, &s.mask_gpu_memory, nullptr);
    vk->FreeBuffer(&s.mask, &s.mask_memory, &s.mask_mapped);
    s.srgb_view = s.storage_view = VK_NULL_HANDLE;
    s.image = VK_NULL_HANDLE;
    s.memory = VK_NULL_HANDLE;
    s.width = s.height = 0;
}

VkImageView LayerIntake::CoreView(const CoreLayers& layers) {
    const auto key = std::make_tuple(layers.image, layers.format, layers.base_layer, layers.count);
    if (auto it = core_views.find(key); it != core_views.end()) {
        return it->second;
    }
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = layers.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vci.format = layers.format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layers.base_layer, layers.count};
    VkImageView view = VK_NULL_HANDLE;
    if (vk->vkCreateImageView(vk->device, &vci, nullptr, &view) != VK_SUCCESS) {
        VR_LOG_ERROR("diorama: can't make a view of the core's layers (format %d)",
                     static_cast<int>(layers.format));
        return VK_NULL_HANDLE;
    }
    if (core_views.size() > 16) { // a core that makes new images: the oldest views go
        for (Slot& s : slots) {
            if (s.submitted) {
                vk->vkWaitForFences(vk->device, 1, &s.fence, VK_TRUE, UINT64_MAX);
            }
        }
        FreeCoreViews();
    }
    core_views.emplace(key, view);
    return view;
}

void LayerIntake::FreeCoreViews() {
    for (auto& [key, view] : core_views) {
        vk->vkDestroyImageView(vk->device, view, nullptr);
    }
    core_views.clear();
}

void LayerIntake::ReadStats(uint32_t index) {
    Slot& s = slots[index];
    if (!s.stats_pending || !queries) {
        return;
    }
    s.stats_pending = false;
    uint64_t t[2] = {};
    if (vk->vkGetQueryPoolResults(vk->device, queries, 2 * index, 2, sizeof(t), t, sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
        t[1] >= t[0]) {
        const double ms = static_cast<double>(t[1] - t[0]) * vk->timestamp_ns / 1e6;
        std::scoped_lock lock{mutex};
        gpu_sum_ms += ms;
        gpu_max_ms = std::max(gpu_max_ms, ms);
        gpu_count++;
    }
}

bool LayerIntake::Submit(const CoreLayers& in, const LayerShaderParams& look) {
    if (!vk || !pipeline || !in.image || in.count == 0 || in.width == 0 || in.height == 0) {
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    const uint32_t count = std::min<uint32_t>(in.count, CoreLayers::kMaxLayers);
    ReadDetail();
    // The array's size: one pixel a block of the picture's, more while there is detail.
    const uint32_t factor =
        PictureScale(in.width, in.height, g_drawn_scale.load(std::memory_order_relaxed));
    const uint32_t scale =
        native ? PassScale(factor, gate.Detail(), in.width / factor,
                           eye_pixels.load(std::memory_order_relaxed), Platform::Standalone())
               : factor;
    const uint32_t shrink = factor / scale;
    const uint32_t width = in.width / shrink, height = in.height / shrink;
    int free_slot = -1;
    {
        std::scoped_lock lock{mutex};
        ring.Update([&](int i) { return SlotDone(slots[static_cast<std::size_t>(i)]); });
        free_slot = ring.ForWrite([&](int i) {
            const Slot& f = slots[static_cast<std::size_t>(i)];
            return f.width == width && f.height == height;
        });
        if (free_slot < 0) {
            stats.left_out++; // the GPU is behind: this picture is never shown
            return false;
        }
        ring.Writing(free_slot);
    }
    const auto index = static_cast<uint32_t>(free_slot);
    Slot& s = slots[index];
    const VkDevice d = vk->device;
    if (s.submitted) {
        s.submitted = false; // finished: the ring gives no other
        ReadStats(index);
    }
    if (s.width != width || s.height != height) {
        if (!MakeSlot(s, width, height)) {
            VR_LOG_ERROR("diorama: no memory for %ux%u layers", width, height);
            return false;
        }
        VR_LOG_INFO("diorama: layers %ux%u for a picture of %ux%u (%ux), %u at the console's "
                    "resolution (step %u)",
                    width, height, in.width, in.height, factor, s.mask_w, s.mask_step);
    }
    s.factor = factor;
    const VkImageView src = CoreView(in);
    if (!src) {
        return false;
    }
    const VkImageLayout read_layout =
        ReadInPlace(in.layout) ? in.layout : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo src_info{sampler, src, read_layout};
    VkDescriptorImageInfo dst_info{VK_NULL_HANDLE, s.storage_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo mask_info{s.mask_gpu, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[3]{};
    for (int i = 0; i < 3; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = s.set;
        w[i].dstBinding = static_cast<uint32_t>(i);
        w[i].descriptorCount = 1;
    }
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[0].pImageInfo = &src_info;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w[1].pImageInfo = &dst_info;
    w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[2].pBufferInfo = &mask_info;
    vk->vkUpdateDescriptorSets(d, 3, w, 0, nullptr);

    FillPush push{};
    uint32_t fill_bits = 0;
    for (uint32_t i = 0; i < count; i++) {
        const CoreLayers::Layer& l = in.layers[i];
        push.depth[i] = 1.0f - std::clamp(l.depth_norm, 0.0f, 1.0f); // Azahar's: 0 at the screen
        if (!l.hud) {
            // Azahar's FillHidden skips HUD and sprite layers; a sprite one is the shader's last resort
            fill_bits |= (l.sprite ? 0x101u : 1u) << i;
        }
    }
    push.info[0] = count;
    push.info[1] = fill_bits;
    push.info[2] = (IsSrgb(in.format) ? 1u : 0u) | (fill ? 2u : 0u);
    // In the array's own pixels.
    push.info[3] = fill_reach.load(std::memory_order_relaxed) * s.mask_step;
    push.mask_info[0] = s.mask_w;
    push.mask_info[1] = s.mask_h;
    push.mask_info[2] = s.mask_step;
    push.mask_info[3] = s.mask_words;
    push.scale[0] = shrink;
    push.scale[1] = scale;
    push.scale[2] = DetailWord(s);
    push.scale[3] = in.width | in.height << 16; // the core's image can be larger

    VkCommandBuffer cmd = s.cmd;
    vk->vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk->vkBeginCommandBuffer(cmd, &bi);
    if (queries) {
        vk->vkCmdResetQueryPool(cmd, queries, 2 * index, 2);
    }
    // The core's layers: its writes before (queue order), read by the pass.
    VkImageMemoryBarrier pre[2]{};
    pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    pre[0].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    pre[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    pre[0].oldLayout = in.layout;
    pre[0].newLayout = read_layout;
    pre[0].srcQueueFamilyIndex = pre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre[0].image = in.image;
    pre[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, in.base_layer, count};
    // The host's array: whatever was in it goes (every layer the stack has is written).
    pre[1] = pre[0];
    pre[1].srcAccessMask = 0;
    pre[1].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    pre[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    pre[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    pre[1].image = s.image;
    pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, CoreLayers::kMaxLayers};
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2,
                             pre);
    vk->vkCmdFillBuffer(cmd, s.mask_gpu, 0, VK_WHOLE_SIZE, 0);
    VkBufferMemoryBarrier filled{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    filled.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    filled.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    filled.srcQueueFamilyIndex = filled.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    filled.buffer = s.mask_gpu;
    filled.size = VK_WHOLE_SIZE;
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1, &filled, 0,
                             nullptr);
    if (queries) {
        // After the barriers: the pass's own time, not the wait for the core's work before it.
        vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queries, 2 * index);
    }
    vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &s.set,
                                0, nullptr);
    vk->vkCmdPushConstants(cmd, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push),
                           &push);
    vk->vkCmdDispatch(cmd, (width + 15) / 16, (height + 15) / 16, count);
    // The array for the XR thread's draws, the alpha for the CPU, the core's image back (and its
    // next writes after this read).
    VkImageMemoryBarrier post[2]{};
    post[0] = pre[1];
    post[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    post[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    post[0].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    post[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    post[1] = pre[0];
    post[1].srcAccessMask = 0;
    post[1].dstAccessMask = 0;
    post[1].oldLayout = read_layout;
    post[1].newLayout = in.layout;
    VkBufferMemoryBarrier to_copy = filled;
    to_copy.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    to_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 1, &to_copy, 2, post);
    const VkBufferCopy whole{0, 0, (VkDeviceSize{DetailWord(s)} + 1) * 4};
    vk->vkCmdCopyBuffer(cmd, s.mask_gpu, s.mask, 1, &whole);
    VkBufferMemoryBarrier to_host = filled;
    to_host.buffer = s.mask;
    to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0,
                             nullptr, 1, &to_host, 0, nullptr);
    if (queries) {
        vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, queries, 2 * index + 1);
    }
    uint32_t hud = 0;
    for (uint32_t i = 0; i < count; i++) {
        hud |= in.layers[i].hud ? 1u << i : 0u;
    }
    shader.Record(cmd, index, {s.srgb_view, s.mask_w, s.mask_h, count, hud}, look);
    vk->vkEndCommandBuffer(cmd);
    vk->vkResetFences(d, 1, &s.fence);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    const VkResult r = queue_lock->With([&] { return vk->vkQueueSubmit(vk->queue, 1, &si, s.fence); });
    if (r != VK_SUCCESS) {
        VR_LOG_ERROR("diorama: layer pass submit failed: %d", static_cast<int>(r));
        return false;
    }
    s.test_done_ns = TestGpu::Queue(TestGpu::Work::Layers, uint64_t{width} * height);
    s.submitted = true;
    s.stats_pending = queries != VK_NULL_HANDLE;
    const double cpu_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    {
        std::scoped_lock lock{mutex};
        s.serial = ++serial;
        s.count = count;
        for (uint32_t i = 0; i < count; i++) {
            s.meta[i] = in.layers[i];
        }
        s.aspect = in.aspect;
        s.detail_read = false;
        newest = free_slot;
        ring.Submitted(free_slot, s.serial);
        cpu_sum_ms += cpu_ms;
        stats.passes++;
        stats.width = width;
        stats.height = height;
        stats.factor = factor;
        stats.scale = scale;
    }
    return true;
}

void LayerIntake::CoreStopped() {
    if (!vk) {
        return;
    }
    for (Slot& s : slots) {
        if (s.submitted) {
            vk->vkWaitForFences(vk->device, 1, &s.fence, VK_TRUE, UINT64_MAX);
        }
    }
    FreeCoreViews();
    ReadDetail();
    std::scoped_lock lock{mutex};
    serial_at_stop = serial; // the XR thread shows nothing until new layers come
}

void LayerIntake::Forget() {
    std::scoped_lock lock{mutex};
    serial_at_stop = serial;
}

VkImage LayerIntake::NewestImage() const {
    std::scoped_lock lock{mutex};
    return newest >= 0 ? slots[static_cast<std::size_t>(newest)].image : VK_NULL_HANDLE;
}

uint64_t LayerIntake::LastSerial() const {
    std::scoped_lock lock{mutex};
    return serial;
}

void LayerIntake::BuildStack(Slot& s) {
    Common::Diorama::OwnedStack& st = s.stack;
    st.width = s.mask_w;
    st.height = s.mask_h;
    st.count = s.count;
    st.serial = s.serial;
    // One copy out of the mapped memory, then the per-pixel work in ordinary memory.
    thread_local std::vector<uint8_t> copy;
    copy.resize(std::size_t{s.mask_words} * 4 * s.count);
    std::memcpy(copy.data(), s.mask_mapped, copy.size());
    const uint8_t* bytes = copy.data();
    const std::size_t px = std::size_t{s.mask_w} * s.mask_h;
    for (uint32_t i = 0; i < Common::Diorama::kMaxLayers; i++) {
        Common::Diorama::OwnedLayer& l = st.layers[i];
        if (i >= s.count) {
            l = {};
            continue;
        }
        const CoreLayers::Layer& m = s.meta[i];
        l.depth_norm = 1.0f - std::clamp(m.depth_norm, 0.0f, 1.0f);
        l.layer_id = static_cast<uint8_t>(std::min<uint32_t>(m.id, Common::Diorama::kMaxLayers - 1));
        l.is_backdrop = m.backdrop;
        l.is_hud = m.hud;
        l.is_sprite = m.sprite;
        l.pixels.resize(px);
        const uint8_t* a = bytes + std::size_t{i} * s.mask_words * 4;
        for (std::size_t p = 0; p < px; p++) {
            l.pixels[p] = uint32_t{a[p]} << 24;
        }
    }
    s.stack_serial = s.serial;
}

bool LayerIntake::Acquire(View* out) {
    int index = -1;
    {
        std::scoped_lock lock{mutex};
        ring.Update([&](int i) { return SlotDone(slots[static_cast<std::size_t>(i)]); });
        // After CoreStopped: nothing until a newer stack than the stopped core's finished.
        index = ring.Take(serial_at_stop);
        if (index < 0) {
            return false;
        }
    }
    Slot& s = slots[static_cast<std::size_t>(index)];
    if (s.stack_serial != s.serial) {
        BuildStack(s);
    }
    out->slot = static_cast<uint32_t>(index);
    out->srgb_view = s.srgb_view;
    out->styled_view = shader.View(out->slot);
    out->generation = s.generation + shader.Generation(out->slot); // both only go up
    out->stack = &s.stack;
    out->tex_scale = static_cast<float>(s.mask_step);
    out->aspect = s.aspect;
    return true;
}

bool LayerIntake::Peek(float* aspect) {
    std::scoped_lock lock{mutex};
    ring.Update([&](int i) { return SlotDone(slots[static_cast<std::size_t>(i)]); });
    const int i = ring.Peek(serial_at_stop);
    if (i < 0) {
        return false;
    }
    *aspect = slots[static_cast<std::size_t>(i)].aspect;
    return true;
}

void LayerIntake::Hold(int slot) {
    std::scoped_lock lock{mutex};
    ring.Hold(slot);
}

bool LayerIntake::SlotDone(const Slot& s) const {
    return TestGpu::Done(s.test_done_ns) &&
           vk->vkGetFenceStatus(vk->device, s.fence) == VK_SUCCESS;
}

/// The counts of the passes that finished since the last picture (the core's thread, which alone
/// writes the slots).
void LayerIntake::ReadDetail() {
    for (uint32_t i = 0; i < kSlots; i++) {
        Slot& s = slots[i];
        if (s.detail_read || !s.submitted || !SlotDone(s)) {
            continue;
        }
        s.detail_read = true;
        ReadStats(i);
        if (s.factor > 1) {
            uint32_t blocks = 0;
            std::memcpy(&blocks,
                        static_cast<const uint8_t*>(s.mask_mapped) + std::size_t{DetailWord(s)} * 4,
                        sizeof(blocks));
            gate.Note(blocks);
            std::scoped_lock lock{mutex};
            stats.detail = blocks;
        }
    }
}

LayerIntake::Stats LayerIntake::TakeStats() {
    std::scoped_lock lock{mutex};
    Stats out = stats;
    out.gpu_avg_ms = gpu_count ? gpu_sum_ms / gpu_count : 0.0;
    out.gpu_max_ms = gpu_max_ms;
    out.cpu_avg_ms = stats.passes ? cpu_sum_ms / stats.passes : 0.0;
    gpu_sum_ms = gpu_max_ms = cpu_sum_ms = 0;
    gpu_count = 0;
    stats.passes = stats.left_out = 0;
    return out;
}

} // namespace PSXR::VR::Diorama
