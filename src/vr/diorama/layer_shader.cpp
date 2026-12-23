// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/diorama/layer_shader.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "vr/diorama/diorama_spv.h"
#include "vr/dynamic_res.h"
#include "vr/log.h"

namespace PSXR::VR::Diorama {

static_assert(Post::PostProcess::kMaxPictures >= LayerShader::kSlots * 8);
namespace {

constexpr VkFormat kUnorm = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kSrgb = VK_FORMAT_R8G8B8A8_SRGB;
constexpr uint32_t kCustom = static_cast<uint32_t>(Post::PostShaderId::Custom);
constexpr float kChainPad = 4.0f; ///< console pixels

struct Push {
    float base[3][4];
    float amp[3][4];
    float look[4];
    uint32_t size[4];
};
static_assert(sizeof(Push) == 128);

double Smooth(double a, double b, double x) {
    const double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

} // namespace

// Azahar's formulas (diorama.frag ApplyDioramaShader), written as base(x) + amp(x) * row(y).
LayerGain GainOf(uint32_t shader) {
    LayerGain g;
    constexpr int kTaps = 48;
    constexpr double kPi = 3.141592654;
    for (int cell = 0; cell < 3; cell++) {
        const auto n = static_cast<std::size_t>(cell);
        double base[3] = {}, amp[3] = {}, dark = 0.0, bright = 0.0;
        for (int i = 0; i < kTaps; i++) {
            const double p = (cell + (i + 0.5) / kTaps) / 3.0; // 0..1 across the console pixel
            for (int ch = 0; ch < 3; ch++) {
                const auto triad = [&](double on, double off) { return ch == cell ? on : off; };
                switch (shader) {
                case 1: // Dot Matrix
                    base[ch] += 1.04 * 0.62;
                    amp[ch] += 1.04 * 0.38 * Smooth(0.47, 0.35, std::abs(p - 0.5));
                    break;
                case 2: { // LCD (lcd3x)
                    constexpr double kOffsets[3] = {0.5, -1.0 / 6.0, -5.0 / 6.0};
                    amp[ch] += 1.08 * (4.0 + std::sin(2.0 * kPi * p + kPi * kOffsets[ch])) / 5.0;
                    break;
                }
                case 3: // LCD Grid (zfast)
                    base[ch] += 1.04 * 0.74 * triad(1.06, 0.96);
                    amp[ch] += 1.04 * 0.26 * triad(1.06, 0.96) * Smooth(0.0, 0.14, p) *
                               Smooth(1.0, 0.86, p);
                    break;
                case 4: // SimpleTex LCD
                    base[ch] += 0.82;
                    amp[ch] += 0.18 * Smooth(0.0, 0.16, p) * Smooth(1.0, 0.84, p);
                    break;
                case 5:
                case 6:
                case 8: // CRT scanlines + triad
                    amp[ch] += triad(1.06, 0.94);
                    break;
                default:
                    base[ch] += 1.0;
                    break;
                }
            }
            double d = 1.0, b = 1.0;
            switch (shader) {
            case 1:
                d = b = Smooth(0.47, 0.35, std::abs(p - 0.5));
                break;
            case 2:
                d = b = (16.0 + std::sin(2.0 * kPi * p)) / 17.0;
                break;
            case 3:
                d = b = Smooth(0.0, 0.14, p) * Smooth(1.0, 0.86, p);
                break;
            case 4:
                d = b = Smooth(0.0, 0.16, p) * Smooth(1.0, 0.84, p);
                break;
            case 5:
            case 6:
            case 8: {
                const double y = (p - 0.5) * (p - 0.5);
                d = 0.36 + 0.82 * std::exp(-y * 11.0);
                b = 0.36 + 0.82 * std::exp(-y * 6.0);
                break;
            }
            default:
                break;
            }
            dark += d;
            bright += b;
        }
        for (std::size_t ch = 0; ch < 3; ch++) {
            g.base[n][ch] = static_cast<float>(base[ch] / kTaps);
            g.amp[n][ch] = static_cast<float>(amp[ch] / kTaps);
        }
        g.row_dark[n] = static_cast<float>(dark / kTaps);
        g.row_bright[n] = static_cast<float>(bright / kTaps);
    }
    return g;
}

LayerShader::~LayerShader() {
    Shutdown();
}

void LayerShader::Init(const Vk& vk_, QueueLock* queue_lock_, PFN_vkGetInstanceProcAddr gipa_) {
    vk = &vk_;
    queue_lock = queue_lock_;
    gipa = gipa_;
}

bool LayerShader::Prepare() {
    if (prepared || failed) {
        return prepared;
    }
    failed = true; // until it is all there
    const VkDevice d = vk->device;
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkDescriptorSetLayoutBinding b[2]{};
    b[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    b[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 2;
    dl.pBindings = b;
    const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSlots},
                                           {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSlots}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kSlots;
    dp.poolSizeCount = 2;
    dp.pPoolSizes = sizes;
    if (vk->vkCreateSampler(d, &sci, nullptr, &sampler) != VK_SUCCESS ||
        vk->vkCreateDescriptorSetLayout(d, &dl, nullptr, &set_layout) != VK_SUCCESS ||
        vk->vkCreateDescriptorPool(d, &dp, nullptr, &pool) != VK_SUCCESS) {
        return false;
    }
    for (Slot& s : slots) {
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = pool;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &set_layout;
        if (vk->vkAllocateDescriptorSets(d, &da, &s.set) != VK_SUCCESS) {
            return false;
        }
    }
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &set_layout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &range;
    if (vk->vkCreatePipelineLayout(d, &pl, nullptr, &pipeline_layout) != VK_SUCCESS) {
        return false;
    }
    const VkShaderModule comp = vk->Module(Spv::kLayerShaderComp, sizeof(Spv::kLayerShaderComp));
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
    if (vk->timestamp_ns > 0.0f) {
        VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        q.queryType = VK_QUERY_TYPE_TIMESTAMP;
        q.queryCount = 2 * kSlots;
        vk->vkCreateQueryPool(d, &q, nullptr, &queries);
    }
    failed = false;
    return prepared = true;
}

void LayerShader::Shutdown() {
    if (!vk || !vk->device) {
        return;
    }
    const VkDevice d = vk->device;
    for (Slot& s : slots) {
        FreeSlot(s);
        s.set = VK_NULL_HANDLE;
        s.timed = false;
    }
    chain.reset(); // after the slots: their framebuffers are of its render pass
    vk->vkDestroyQueryPool(d, queries, nullptr);
    vk->vkDestroyPipeline(d, pipeline, nullptr);
    vk->vkDestroyPipelineLayout(d, pipeline_layout, nullptr);
    vk->vkDestroyDescriptorPool(d, pool, nullptr);
    vk->vkDestroyDescriptorSetLayout(d, set_layout, nullptr);
    vk->vkDestroySampler(d, sampler, nullptr);
    queries = VK_NULL_HANDLE;
    pipeline = VK_NULL_HANDLE;
    pipeline_layout = VK_NULL_HANDLE;
    pool = VK_NULL_HANDLE;
    set_layout = VK_NULL_HANDLE;
    sampler = VK_NULL_HANDLE;
    prepared = failed = chain_failed = false;
    vk = nullptr;
}

bool LayerShader::MakeImage(Image* img, uint32_t w, uint32_t h, uint32_t count, uint32_t levels,
                            VkImageUsageFlags usage) {
    FreeImage(img);
    const VkDevice d = vk->device;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    // sRGB so the smaller levels are averaged in linear light; written through UNORM views.
    ici.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = kSrgb;
    ici.extent = {w, h, 1};
    ici.mipLevels = levels;
    ici.arrayLayers = count;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vk->vkCreateImage(d, &ici, nullptr, &img->image) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vk->vkGetImageMemoryRequirements(d, img->image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk->FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vk->vkAllocateMemory(d, &mai, nullptr, &img->memory) != VK_SUCCESS ||
        vk->vkBindImageMemory(d, img->image, img->memory, 0) != VK_SUCCESS) {
        FreeImage(img);
        return false;
    }
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = img->image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vci.format = kUnorm;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, count};
    if (vk->vkCreateImageView(d, &vci, nullptr, &img->array) != VK_SUCCESS) {
        FreeImage(img);
        return false;
    }
    img->width = w;
    img->height = h;
    img->count = count;
    img->usage = usage;
    return true;
}

void LayerShader::FreeImage(Image* img) {
    const VkDevice d = vk->device;
    for (VkImageView v : img->layers) {
        vk->vkDestroyImageView(d, v, nullptr);
    }
    vk->vkDestroyImageView(d, img->array, nullptr);
    vk->vkDestroyImage(d, img->image, nullptr);
    vk->vkFreeMemory(d, img->memory, nullptr);
    *img = Image{};
}

void LayerShader::FreeSlot(Slot& s) {
    s.drawn = false;
    if (!s.out.image) {
        return;
    }
    for (VkFramebuffer& f : s.framebuffers) {
        vk->vkDestroyFramebuffer(vk->device, f, nullptr);
        f = VK_NULL_HANDLE;
    }
    vk->vkDestroyImageView(vk->device, s.out_view, nullptr);
    s.out_view = VK_NULL_HANDLE;
    FreeImage(&s.out);
    FreeImage(&s.custom_src);
    s.generation++;
}

bool LayerShader::EnsureSlot(Slot& s, const Source& in, bool custom) {
    const uint32_t w = in.console_w * kScale, h = in.console_h * kScale;
    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
        (custom ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_STORAGE_BIT);
    if (s.out.image && s.out.width == w && s.out.height == h && s.out.count >= in.count &&
        s.out.usage == usage) {
        return true;
    }
    FreeSlot(s);
    const VkDevice d = vk->device;
    bool ok = MakeImage(&s.out, w, h, in.count, kLevels, usage);
    if (ok) {
        VkImageViewUsageCreateInfo sampled{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
        sampled.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.pNext = &sampled;
        vci.image = s.out.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        vci.format = kSrgb;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, kLevels, 0, in.count};
        ok = vk->vkCreateImageView(d, &vci, nullptr, &s.out_view) == VK_SUCCESS;
    }
    if (ok && custom) {
        ok = MakeImage(&s.custom_src, in.console_w, in.console_h, in.count, 1,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT);
        for (uint32_t i = 0; ok && i < in.count; i++) {
            for (Image* img : {&s.out, &s.custom_src}) {
                VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                vci.image = img->image;
                vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vci.format = kUnorm;
                vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, i, 1};
                ok = ok && vk->vkCreateImageView(d, &vci, nullptr, &img->layers[i]) == VK_SUCCESS;
            }
            s.framebuffers[i] = ok ? chain->MakeLayerFramebuffer(s.out.layers[i], w, h) : VK_NULL_HANDLE;
            ok = ok && s.framebuffers[i];
        }
    }
    s.generation++;
    if (!ok) {
        VR_LOG_ERROR("diorama: no %ux%u images for the shader on %u layers", w, h, in.count);
        FreeSlot(s);
        return false;
    }
    return true;
}

// The smaller levels, each from the one before; every level is left readable.
void LayerShader::Smaller(VkCommandBuffer cmd, const Image& img, VkImageLayout from,
                          VkPipelineStageFlags stage, VkAccessFlags access) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img.image;
    for (uint32_t level = 1; level < kLevels; level++) {
        VkImageMemoryBarrier two[2] = {b, b};
        two[0].srcAccessMask = level == 1 ? access : VkAccessFlags{VK_ACCESS_TRANSFER_WRITE_BIT};
        two[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        two[0].oldLayout = level == 1 ? from : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        two[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        two[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 1, 0, img.count};
        two[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        two[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        two[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        two[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, img.count};
        vk->vkCmdPipelineBarrier(cmd, level == 1 ? stage : VkPipelineStageFlags{VK_PIPELINE_STAGE_TRANSFER_BIT},
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, two);
        VkImageBlit blit{};
        const auto size = [&](uint32_t l) {
            return VkOffset3D{static_cast<int32_t>(std::max(1u, img.width >> l)),
                              static_cast<int32_t>(std::max(1u, img.height >> l)), 1};
        };
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, img.count};
        blit.srcOffsets[1] = size(level - 1);
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, img.count};
        blit.dstOffsets[1] = size(level);
        vk->vkCmdBlitImage(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, img.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    }
    VkImageMemoryBarrier end[2] = {b, b};
    end[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    end[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    end[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    end[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    end[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, kLevels - 1, 0, img.count};
    end[1] = end[0];
    end[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    end[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    end[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, kLevels - 1, 1, 0, img.count};
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 2, end);
}

void LayerShader::Record(VkCommandBuffer cmd, uint32_t slot, const Source& in,
                         const LayerShaderParams& params) {
    if (!vk || slot >= kSlots) {
        return;
    }
    Slot& s = slots[slot];
    if (s.timed && queries) { // this slot's last pass is done with
        s.timed = false;
        uint64_t t[2] = {};
        if (vk->vkGetQueryPoolResults(vk->device, queries, 2 * slot, 2, sizeof(t), t, sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
            t[1] >= t[0]) {
            const double ms = static_cast<double>(t[1] - t[0]) * vk->timestamp_ns / 1e6;
            DynamicRes::NotePicturePassGpu(ms); // as the Shader over the flat screen
            std::scoped_lock lock{stats_mutex};
            gpu_sum += ms;
            gpu_max = std::max(gpu_max, ms);
            gpu_count++;
        }
    }
    const bool custom = params.shader == kCustom;
    if (params.shader == 0 || (!custom && params.strength <= 0.001f)) {
        FreeSlot(s);
        return;
    }
    const bool was_drawn = s.drawn;
    s.drawn = false;
    const uint32_t count = std::min<uint32_t>(in.count, 8);
    if (!in.srgb_view || count == 0 || in.console_w == 0 || in.console_h == 0 || !Prepare()) {
        return;
    }
    if (custom) {
        if (!gipa || chain_failed) {
            return;
        }
        if (!chain) {
            chain = std::make_unique<Post::PostProcess>();
            if (!chain->Init(gipa, vk->instance, vk->gpu, vk->device, vk->queue_family, vk->queue,
                             queue_lock, true)) {
                chain_failed = true;
                return;
            }
        }
        if (!chain->LayerChainReady(params.custom, in.console_w * kScale, in.console_h * kScale)) {
            return; // compiling, or it failed (logged): the layers as they are
        }
    }
    Source src = in;
    src.count = count;
    if (!EnsureSlot(s, src, custom)) {
        return;
    }
    const Image& dst = custom ? s.custom_src : s.out;
    const VkDescriptorImageInfo src_info{sampler, in.srgb_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo dst_info{VK_NULL_HANDLE, dst.array, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2]{};
    for (uint32_t i = 0; i < 2; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = s.set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType =
            i == 0 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[i].pImageInfo = i == 0 ? &src_info : &dst_info;
    }
    vk->vkUpdateDescriptorSets(vk->device, 2, w, 0, nullptr);

    Push push{};
    const uint32_t scale = custom ? 1 : kScale;
    if (!custom) {
        const LayerGain g = GainOf(params.shader);
        for (std::size_t i = 0; i < 3; i++) {
            for (std::size_t ch = 0; ch < 3; ch++) {
                push.base[i][ch] = g.base[i][ch];
                push.amp[i][ch] = g.amp[i][ch];
            }
            push.base[i][3] = g.row_dark[i];
            push.amp[i][3] = g.row_bright[i];
        }
        push.look[0] = 1.0f; // Shader Strength is diorama.frag's
        push.look[1] = params.shader == static_cast<uint32_t>(Post::PostShaderId::CrtGeom) ? 1.0f : 0.0f;
    }
    push.look[2] = static_cast<float>(scale);
    push.look[3] = custom ? kChainPad : 1.0f;
    push.size[0] = in.console_w;
    push.size[1] = in.console_h;
    push.size[2] = in.hud;

    if (queries) {
        vk->vkCmdResetQueryPool(cmd, queries, 2 * slot, 2);
    }
    // The layers were just written by LayerIntake's compute pass; what was in the target goes.
    VkImageMemoryBarrier pre{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    pre.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    pre.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    pre.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    pre.srcQueueFamilyIndex = pre.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre.image = dst.image;
    pre.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, dst.count};
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &pre);
    if (queries) {
        vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queries, 2 * slot);
    }
    vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &s.set, 0,
                                nullptr);
    vk->vkCmdPushConstants(cmd, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vk->vkCmdDispatch(cmd, (in.console_w * scale + 7) / 8, (in.console_h * scale + 7) / 8, count);
    if (custom) {
        VkImageMemoryBarrier b[2] = {pre, pre};
        b[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        b[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b[0].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        b[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        // The whole target: the HUD's layer isn't drawn, but is in the view.
        b[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b[1].image = s.out.image;
        b[1].subresourceRange.layerCount = s.out.count;
        vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
        for (uint32_t i = 0; i < count; i++) {
            if (!(in.hud & (1u << i))) {
                chain->DrawLayer(cmd, slot * 8 + i, s.custom_src.layers[i], in.console_w, in.console_h,
                                 s.framebuffers[i]);
            }
        }
        Smaller(cmd, s.out, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    } else {
        Smaller(cmd, s.out, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_WRITE_BIT);
    }
    if (queries) {
        vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, queries, 2 * slot + 1);
        s.timed = true;
    }
    s.drawn = true;
    if (!was_drawn) {
        s.generation++; // it may have been bound without its picture
    }
    std::scoped_lock lock{stats_mutex};
    log_shader = params.shader;
    log_w = s.out.width;
    log_h = s.out.height;
    log_layers = count - static_cast<uint32_t>(std::popcount(in.hud & ((1u << count) - 1u)));
}

void LayerShader::LogSecond(double seconds) {
    std::scoped_lock lock{stats_mutex};
    if (gpu_count == 0) {
        return;
    }
    VR_LOG_INFO("diorama: %.1fs: shader %s on %u layers at %ux%u, %u sets, GPU %.3f ms a set, %.3f max",
                seconds, Post::ShaderLabel(static_cast<Post::PostShaderId>(log_shader)), log_layers,
                log_w, log_h, gpu_count, gpu_sum / gpu_count, gpu_max);
    gpu_sum = gpu_max = 0.0;
    gpu_count = 0;
}

} // namespace PSXR::VR::Diorama
