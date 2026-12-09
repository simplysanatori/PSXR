// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// PSXR frame gen: Azahar VR's frame_gen.cpp (fix/super-res-stabilise 3bb6fc016) on plain Vulkan
// (frame_gen.h says what changed and why). Azahar's code is kept where it carries over:
// CreateRgbaImage, CheckDeviceCaps, EnsureModulesLoaded, EnsureEye (with the 45-frame settle),
// ProcessEye's copies, LSFG calls and barriers, PickSlot, the rate counter and the states.

#include "vr/framegen/frame_gen.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <tuple>
#include <utility>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "vr/framegen/dll_files.h"
#include "vr/framegen/frame_gen_place.h"
#include "vr/framegen/lsfg/lsfg.h"
#include "vr/log.h"
#include "vr/post/glsl_compile.h"
#include "vr/post/post_shaders.h"

namespace PSXR::VR::FrameGen {

#define PSXR_FG_FNS(X)                                                                             \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory)         \
    X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView)                \
    X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateRenderPass) X(vkDestroyRenderPass)    \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout)                          \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout)           \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets)               \
    X(vkUpdateDescriptorSets) X(vkCreateShaderModule) X(vkDestroyShaderModule)                     \
    X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateCommandPool)                       \
    X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkResetCommandBuffer)                    \
    X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence) X(vkDestroyFence)               \
    X(vkWaitForFences) X(vkResetFences) X(vkQueueSubmit) X(vkQueueWaitIdle)                        \
    X(vkCmdPipelineBarrier) X(vkCmdCopyImage) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass)        \
    X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdSetViewport)      \
    X(vkCmdSetScissor) X(vkCmdDraw) X(vkCreateQueryPool) X(vkDestroyQueryPool)                   \
    X(vkGetQueryPoolResults) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp)

namespace {

struct Fns {
#define PSXR_FG_DECLARE(name) PFN_##name name = nullptr;
    PSXR_FG_FNS(PSXR_FG_DECLARE)
#undef PSXR_FG_DECLARE
};

constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;

struct GpuImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView unorm_view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE; ///< PSXR: real_cur is drawn into
    uint32_t width = 0;
    uint32_t height = 0;
    bool initialized = false;
};

uint32_t FindMemoryType(const VkPhysicalDeviceMemoryProperties& props, uint32_t bits,
                        VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < props.memoryTypeCount; i++) {
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want) {
            return i;
        }
    }
    return UINT32_MAX;
}

// The Shader pass's push block (the copy draw uses its plain-copy fragment shader).
struct CopyPush {
    float src_w, src_h, dst_w, dst_h;
    float base_w, base_h, cc_mode, frame_count;
    float strength, curvature, preserve_alpha, pad1;
    float uv_left, uv_top, uv_right, uv_bottom;
};

struct EyeChain {
    lsfg_chain* chain = nullptr;
    std::array<GpuImage, LSFG_MAX_GENERATIONS> out{};
    GpuImage real_cur{};
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t flow_pct = 0;
    uint64_t count = 0;
    // A new screen size waits kRebuildSettleFrames before the chain is rebuilt: each rebuild
    // waits for the GPU and starts the frame history again.
    uint32_t pending_w = 0;
    uint32_t pending_h = 0;
    int pending_frames = 0;
};

constexpr int kRebuildSettleFrames = 45;

// PSXR: a picture the core's thread staged for the XR thread (one image per eye).
struct Slot {
    GpuImage eye[2]{};
    uint32_t width = 0, height = 0;
    bool stereo = false;
    float aspect = 4.0f / 3.0f;
    uint32_t scale = 1;
};
constexpr int kSlots = 3; ///< the XR thread's, the newest, and the one being staged

const char* StateName(FrameGenState s) {
    switch (s) {
    case FrameGenState::Off:
        return "off";
    case FrameGenState::Active:
        return "active";
    case FrameGenState::MissingDll:
        return "no Lossless.dll";
    case FrameGenState::UnsupportedGpu:
        return "GPU not supported";
    case FrameGenState::Error:
        return "error";
    }
    return "?";
}

/// SetFrameGenState, logged when it changes.
void SetState(FrameGenState s) {
    const FrameGenState old = GetFrameGenState();
    if (old != s) {
        VR_LOG_INFO("lsfg: %s -> %s", StateName(old), StateName(s));
    }
    SetFrameGenState(s);
}

bool ReadInPlace(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_GENERAL;
}

} // namespace

struct FrameGen::Impl {
    Fns vk{};
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    QueueLock* queue_lock = nullptr;
    VkPhysicalDeviceMemoryProperties mem_props{};
    VkDeviceSize ubo_align = 256;

    bool init_done = false;
    bool gpu_supported = false;
    bool trace = false; ///< PSXR_LSFG_TRACE=1

    // ---- The XR thread (Refresh; xr_mutex) ----
    std::mutex xr_mutex;
    bool mods_loaded = false;
    int64_t next_dll_probe_ns = 0;
    lsfg_modules mods{};
    std::array<EyeChain, 2> eyes{};
    FrameGenPacer pacer{}; ///< PSXR: one for both eyes (the same slot in each)
    // PSXR (extends Azahar): frames placed at the refreshes when the cadence is uneven
    // (frame_gen_place.h). The even cases keep Azahar's pacer and PickSlot.
    FrameGenPlacer placer{};
    bool placed = false;      ///< the last game frame's frames were placed
    int placed_ngen = 0;
    float placed_alpha[LSFG_MAX_GENERATIONS] = {};
    uint64_t arrivals = 0;
    uint64_t refreshes = 0;
    int show_k = 1;           ///< placed: a new frame every show_k refreshes (60 at 120 Hz: 2)
    int cadence_score = 0;    ///< -30..30: game frames the cadence looked uneven, less even
    int last_pick = 0;        ///< placed: what a refresh between two show refreshes keeps
    FrameGenRateCounter rate_counter{};
    uint32_t chain_builds = 0;
    uint32_t stats_windows = 0;
    VkCommandPool xr_pool = VK_NULL_HANDLE;
    VkCommandBuffer xr_cmd = VK_NULL_HANDLE;
    VkFence xr_fence = VK_NULL_HANDLE;
    bool xr_in_flight = false;
    // GPU time of the new-frame work (timestamps: start, after the flow history, end).
    VkQueryPool timestamps = VK_NULL_HANDLE;
    float timestamp_period = 0.0f;
    bool timed = false;
    int timed_gens = 0;
    double ms_shared = 0.0, ms_gen = 0.0;
    uint32_t timed_frames = 0, timed_gen_frames = 0;
    std::atomic<bool> stage_wanted{false}; ///< the core's thread stages only while it can run

    // ---- The core's thread (Stage) ----
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[2] = {};
    VkPipeline pipeline = VK_NULL_HANDLE;
    std::thread spv_thread;
    std::atomic<bool> spv_ready{false};
    std::vector<uint32_t> spv_vert, spv_frag;
    bool pipeline_failed = false;
    VkCommandPool stage_pool = VK_NULL_HANDLE;
    VkCommandBuffer stage_cmd = VK_NULL_HANDLE;
    VkFence stage_fence = VK_NULL_HANDLE;
    bool stage_in_flight = false;
    std::vector<VkImageView> stage_views;
    uint64_t last_staged = 0;
    bool have_staged = false;

    // ---- The ring between them (ring_mutex) ----
    std::mutex ring_mutex;
    std::array<Slot, kSlots> ring{};
    int latest = -1; ///< staged, not taken yet
    int in_use = -1; ///< the XR thread's

    static VkResult SubmitCb(VkQueue q, const VkSubmitInfo* info, VkFence f, void* user) {
        auto* self = static_cast<Impl*>(user);
        return self->queue_lock->With([&] { return self->vk.vkQueueSubmit(q, 1, info, f); });
    }

    static void LogCb(int is_error, const char* msg, void*) {
        if (is_error) {
            VR_LOG_ERROR("%s", msg);
        } else {
            VR_LOG_INFO("%s", msg);
        }
    }

    bool CheckDeviceCaps(PFN_vkGetInstanceProcAddr gipa, VkInstance instance) {
        auto features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            gipa(instance, "vkGetPhysicalDeviceFeatures2"));
        auto format_props = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(
            gipa(instance, "vkGetPhysicalDeviceFormatProperties"));
        if (!features2 || !format_props) {
            return false;
        }
        VkPhysicalDeviceRobustness2FeaturesEXT rob{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
        VkPhysicalDeviceShaderFloat16Int8Features f16{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES};
        f16.pNext = &rob;
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &f16;
        features2(physical, &f2);
        const VkPhysicalDeviceFeatures& f0 = f2.features;
        const char* missing = nullptr;
        if (!f16.shaderFloat16) {
            missing = "shaderFloat16";
        } else if (!f0.shaderStorageImageExtendedFormats) {
            missing = "shaderStorageImageExtendedFormats";
        } else if (!f0.shaderStorageImageWriteWithoutFormat) {
            missing = "shaderStorageImageWriteWithoutFormat";
        } else if (!rob.nullDescriptor) {
            missing = "nullDescriptor (VK_EXT_robustness2)";
        }
        // PSXR: the host turns on every feature the GPU has (vr/libretro/vulkan_device.cpp), so
        // what is supported here is enabled on the device.
        for (const VkFormat fmt :
             {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT}) {
            if (missing) {
                break;
            }
            VkFormatProperties fp{};
            format_props(physical, fmt, &fp);
            const VkFormatFeatureFlags need =
                VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            if ((fp.optimalTilingFeatures & need) != need) {
                missing = "storage+linear R8/RGBA8/RGBA16F";
            }
        }
        if (missing) {
            VR_LOG_WARNING("lsfg: GPU lacks %s", missing);
            return false;
        }
        return true;
    }


    bool CreateRgbaImage(uint32_t width, uint32_t height, VkImageUsageFlags usage, bool storage,
                         bool framebuffer, GpuImage& out) {
        out = {};
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        if (storage) { // Azahar's flags for the chain's output views
            ci.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
        }
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = kFormat;
        ci.extent = {width, height, 1};
        ci.mipLevels = 1;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = usage;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        bool ok = vk.vkCreateImage(device, &ci, nullptr, &out.image) == VK_SUCCESS;
        if (ok) {
            VkMemoryRequirements mr{};
            vk.vkGetImageMemoryRequirements(device, out.image, &mr);
            const uint32_t mt = FindMemoryType(mem_props, mr.memoryTypeBits,
                                               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.allocationSize = mr.size;
            mai.memoryTypeIndex = mt;
            ok = mt != UINT32_MAX &&
                 vk.vkAllocateMemory(device, &mai, nullptr, &out.memory) == VK_SUCCESS &&
                 vk.vkBindImageMemory(device, out.image, out.memory, 0) == VK_SUCCESS;
        }
        if (ok) {
            VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vci.image = out.image;
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = kFormat;
            vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            ok = vk.vkCreateImageView(device, &vci, nullptr, &out.unorm_view) == VK_SUCCESS;
        }
        if (ok && framebuffer) {
            VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fbci.renderPass = render_pass;
            fbci.attachmentCount = 1;
            fbci.pAttachments = &out.unorm_view;
            fbci.width = width;
            fbci.height = height;
            fbci.layers = 1;
            ok = vk.vkCreateFramebuffer(device, &fbci, nullptr, &out.framebuffer) == VK_SUCCESS;
        }
        if (!ok) {
            VR_LOG_ERROR("lsfg: image %ux%u create failed", width, height);
            DestroyRgbaImage(out);
            return false;
        }
        out.width = width;
        out.height = height;
        out.initialized = false;
        return true;
    }

    void DestroyRgbaImage(GpuImage& im) {
        if (im.framebuffer) {
            vk.vkDestroyFramebuffer(device, im.framebuffer, nullptr);
        }
        if (im.unorm_view) {
            vk.vkDestroyImageView(device, im.unorm_view, nullptr);
        }
        if (im.image) {
            vk.vkDestroyImage(device, im.image, nullptr);
        }
        if (im.memory) {
            vk.vkFreeMemory(device, im.memory, nullptr);
        }
        im = {};
    }

    void Barrier(VkCommandBuffer cb, VkImage image, VkImageLayout old_layout,
                 VkImageLayout new_layout, VkPipelineStageFlags src_stage, VkAccessFlags src_access,
                 VkPipelineStageFlags dst_stage, VkAccessFlags dst_access, uint32_t layer = 0) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = src_access;
        b.dstAccessMask = dst_access;
        b.oldLayout = old_layout;
        b.newLayout = new_layout;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
        vk.vkCmdPipelineBarrier(cb, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
    }

    bool EnsureModulesLoaded(int64_t now_ns) {
        if (mods_loaded) {
            return true;
        }
        if (g_frame_gen_recheck.exchange(false, std::memory_order_relaxed)) {
            next_dll_probe_ns = 0; // Import Lossless.dll: look again now
        }
        if (next_dll_probe_ns != 0 && now_ns < next_dll_probe_ns) {
            return false;
        }
        next_dll_probe_ns = now_ns + 2'000'000'000LL; // re-check every 2s if missing
        int last_err = LSFG_NOT_INSTALLED;
        bool tried = false;
        for (const std::string& path : CandidatePaths()) {
            std::error_code ec;
            if (path.empty() || !std::filesystem::is_regular_file(path, ec)) {
                continue;
            }
            tried = true;
            const int r = lsfg_dll_load(path.c_str(), &mods);
            if (r == LSFG_OK) {
                mods_loaded = true;
                // The logs never carry the home folder's name.
                VR_LOG_INFO("lsfg: loaded %d SPIR-V shaders from %s", mods.n,
                            ShownPath(path).c_str());
                return true;
            }
            last_err = r;
            VR_LOG_WARNING("lsfg: %s failed: %s", ShownPath(path).c_str(), lsfg_status_name(r));
        }
        SetState(!tried || last_err == LSFG_NOT_INSTALLED ? FrameGenState::MissingDll
                                                         : FrameGenState::Error);
        return false;
    }


    void WaitQueueIdle() {
        if (queue) {
            queue_lock->With([&] { return vk.vkQueueWaitIdle(queue); });
        }
    }

    void DestroyEye(EyeChain& e) {
        if (!e.chain && !e.real_cur.image && !e.out[0].image) {
            return;
        }
        WaitQueueIdle();
        if (e.chain) {
            lsfg_chain_free(e.chain);
            e.chain = nullptr;
        }
        for (GpuImage& im : e.out) {
            DestroyRgbaImage(im);
        }
        DestroyRgbaImage(e.real_cur);
        e.width = 0;
        e.height = 0;
        e.flow_pct = 0;
        e.count = 0;
    }

    void DestroyAllEyes() {
        for (EyeChain& e : eyes) {
            DestroyEye(e);
        }
        pacer.Reset();
        placer.Reset();
        placed = false;
        placed_ngen = 0;
    }

    bool EnsureEye(EyeChain& e, uint32_t width, uint32_t height, uint32_t flow_pct) {
        if (e.chain && e.width == width && e.height == height && e.flow_pct == flow_pct) {
            if (e.pending_frames > 0) {
                // Back to the chain's size before a rebuild: its history is old by now
                e.pending_frames = 0;
                e.count = 0;
            }
            return true;
        }
        if (e.chain && e.flow_pct == flow_pct) {
            if (width != e.pending_w || height != e.pending_h) {
                e.pending_w = width;
                e.pending_h = height;
                e.pending_frames = 0;
            }
            if (++e.pending_frames < kRebuildSettleFrames) {
                return false; // the real frame shows meanwhile
            }
        }
        e.pending_frames = 0;
        DestroyEye(e);
        const VkImageUsageFlags out_usage =
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        const VkImageUsageFlags real_usage = VK_IMAGE_USAGE_SAMPLED_BIT |
                                             VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        VkImageView raw_views[LSFG_MAX_GENERATIONS]{};
        for (int g = 0; g < LSFG_MAX_GENERATIONS; g++) {
            if (!CreateRgbaImage(width, height, out_usage, true, false, e.out[g])) {
                DestroyEye(e);
                return false;
            }
            raw_views[g] = e.out[g].unorm_view;
        }
        if (!CreateRgbaImage(width, height, real_usage, false, false, e.real_cur)) {
            DestroyEye(e);
            return false;
        }
        lsfg_vk_ctx ctx{};
        ctx.device = device;
        ctx.queue = queue;
        ctx.queue_family = queue_family;
        ctx.ubo_align = ubo_align;
        ctx.mem_props = mem_props;
        ctx.get_device_proc_addr = gdpa;
        ctx.queue_submit = &SubmitCb;
        ctx.log_msg = &LogCb;
        ctx.user = this;
        e.chain = lsfg_chain_new(&ctx, &mods, VkExtent2D{width, height},
                                 FrameGenFlowScale(flow_pct), raw_views);
        if (!e.chain) {
            DestroyEye(e);
            return false;
        }
        e.width = width;
        e.height = height;
        e.flow_pct = flow_pct;
        chain_builds++;
        VR_LOG_INFO("lsfg: chain %ux%u, flow scale %u%% (build %u)", width, height, flow_pct,
                    chain_builds);
        e.count = 0;
        return true;
    }


    bool EnsurePipeline() {
        if (pipeline || pipeline_failed) {
            return pipeline != VK_NULL_HANDLE;
        }
        if (!spv_ready.load(std::memory_order_acquire)) {
            return false;
        }
        const auto module = [&](const std::vector<uint32_t>& spv) {
            VkShaderModule m = VK_NULL_HANDLE;
            VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            smci.codeSize = spv.size() * sizeof(uint32_t);
            smci.pCode = spv.data();
            if (spv.empty() || vk.vkCreateShaderModule(device, &smci, nullptr, &m) != VK_SUCCESS) {
                return VkShaderModule{VK_NULL_HANDLE};
            }
            return m;
        };
        const VkShaderModule vs = module(spv_vert);
        const VkShaderModule fs = module(spv_frag);
        if (vs && fs) {
            VkPipelineShaderStageCreateInfo stages[2]{};
            stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
            stages[0].module = vs;
            stages[0].pName = "main";
            stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[1].module = fs;
            stages[1].pName = "main";
            VkPipelineVertexInputStateCreateInfo vi{
                VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo ia{
                VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo vp{
                VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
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
            const VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                                 VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dyn{
                VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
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
            gpci.layout = layout;
            gpci.renderPass = render_pass;
            if (vk.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpci, nullptr,
                                             &pipeline) != VK_SUCCESS) {
                pipeline = VK_NULL_HANDLE;
            }
        }
        if (vs) {
            vk.vkDestroyShaderModule(device, vs, nullptr);
        }
        if (fs) {
            vk.vkDestroyShaderModule(device, fs, nullptr);
        }
        if (!pipeline) {
            VR_LOG_ERROR("lsfg: the copy pipeline could not be made");
            pipeline_failed = true;
        }
        return pipeline != VK_NULL_HANDLE;
    }


    bool WaitFence(VkFence f, bool* in_flight) {
        if (!*in_flight) {
            return true;
        }
        const VkResult r = vk.vkWaitForFences(device, 1, &f, VK_TRUE, 2'000'000'000ull);
        if (r != VK_SUCCESS) {
            VR_LOG_ERROR("lsfg: the frame generation pass did not finish (%d)", static_cast<int>(r));
            return false;
        }
        *in_flight = false;
        return true;
    }

    /// After the XR fence: the last new-frame work's GPU times.
    void ReadTimes() {
        if (!timed) {
            return;
        }
        timed = false;
        uint64_t ts[3] = {};
        if (vk.vkGetQueryPoolResults(device, timestamps, 0, 3, sizeof(ts), ts, sizeof(uint64_t),
                                     VK_QUERY_RESULT_64_BIT) != VK_SUCCESS ||
            ts[1] < ts[0] || ts[2] < ts[1]) {
            return;
        }
        ms_shared += static_cast<double>(ts[1] - ts[0]) * timestamp_period * 1e-6;
        timed_frames++;
        if (timed_gens > 0) {
            ms_gen += static_cast<double>(ts[2] - ts[1]) * timestamp_period * 1e-6 / timed_gens;
            timed_gen_frames++;
        }
    }

    bool WaitStage() {
        const bool ok = WaitFence(stage_fence, &stage_in_flight);
        if (ok) {
            for (VkImageView v : stage_views) {
                vk.vkDestroyImageView(device, v, nullptr);
            }
            stage_views.clear();
        }
        return ok;
    }

    VkImageView SourceView(const ScreenImage& image) {
        if (image.view) {
            return image.view;
        }
        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = image.image;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = image.format;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, image.layer, 1};
        VkImageView view = VK_NULL_HANDLE;
        if (vk.vkCreateImageView(device, &ivci, nullptr, &view) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        stage_views.push_back(view);
        return view;
    }

    /// PSXR: the eye's picture into the slot's image (a draw: any sampled source); the render
    /// pass leaves it in TRANSFER_SRC_OPTIMAL for Refresh's copies.
    void StageEye(GpuImage& dst, int eye, VkImageView src, VkImageLayout src_layout,
                  const PixelRect& r) {
        CopyPush push{};
        push.src_w = static_cast<float>(r.width);
        push.src_h = static_cast<float>(r.height);
        push.dst_w = static_cast<float>(dst.width);
        push.dst_h = static_cast<float>(dst.height);
        push.base_w = push.src_w;
        push.base_h = push.src_h;
        push.strength = 1.0f;
        push.uv_left = static_cast<float>(r.x);
        push.uv_top = static_cast<float>(r.y);
        push.uv_right = static_cast<float>(r.x + static_cast<int32_t>(r.width));
        push.uv_bottom = static_cast<float>(r.y + static_cast<int32_t>(r.height));
        VkDescriptorImageInfo dii{sampler, src, src_layout};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = sets[eye];
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &dii;
        vk.vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = render_pass;
        rpbi.framebuffer = dst.framebuffer;
        rpbi.renderArea = {{0, 0}, {dst.width, dst.height}};
        vk.vkCmdBeginRenderPass(stage_cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport vp{0.0f, 0.0f, static_cast<float>(dst.width),
                            static_cast<float>(dst.height), 0.0f, 1.0f};
        const VkRect2D area{{0, 0}, {dst.width, dst.height}};
        vk.vkCmdSetViewport(stage_cmd, 0, 1, &vp);
        vk.vkCmdSetScissor(stage_cmd, 0, 1, &area);
        vk.vkCmdBindPipeline(stage_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vk.vkCmdBindDescriptorSets(stage_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1,
                                   &sets[eye], 0, nullptr);
        vk.vkCmdPushConstants(stage_cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                              &push);
        vk.vkCmdDraw(stage_cmd, 3, 1, 0, 0);
        vk.vkCmdEndRenderPass(stage_cmd);
        dst.initialized = true;
    }

    /// Azahar's ProcessEye, the new-frame half: the picture into the chain's input and real_cur,
    /// the flow history always (then GenerateEye: `ngen` frames).
    void IngestEye(EyeChain& e, GpuImage& src) {
        VkCommandBuffer cb = xr_cmd;
        const VkImage dst_in = lsfg_chain_input(e.chain, e.count);
        VkImageCopy region{};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = {e.width, e.height, 1};
        Barrier(cb, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT);
        Barrier(cb, e.real_cur.image,
                e.real_cur.initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                       : VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT);
        Barrier(cb, dst_in, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        vk.vkCmdCopyImage(cb, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_in,
                          VK_IMAGE_LAYOUT_GENERAL, 1, &region);
        vk.vkCmdCopyImage(cb, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, e.real_cur.image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        Barrier(cb, e.real_cur.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT);
        e.real_cur.initialized = true;
        // Always update optical-flow history so Target-FPS fractional beats stay seamless.
        lsfg_chain_shared(e.chain, cb, e.count);
    }

    /// The frames themselves (after both eyes' IngestEye, so the timestamps part them).
    void GenerateEye(EyeChain& e, int ngen) {
        VkCommandBuffer cb = xr_cmd;
        if (e.count >= 1 && ngen > 0) {
            for (int g = 0; g < ngen; g++) {
                Barrier(cb, e.out[g].image,
                        e.out[g].initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                             : VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_ACCESS_SHADER_WRITE_BIT);
            }
            for (int g = 0; g < ngen; g++) {
                lsfg_chain_generate(e.chain, cb, e.count, static_cast<size_t>(ngen),
                                    static_cast<size_t>(g));
            }
            for (int g = 0; g < ngen; g++) {
                Barrier(cb, e.out[g].image, VK_IMAGE_LAYOUT_GENERAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
                e.out[g].initialized = true;
            }
        }
        e.count++;
    }

    void DropRing() {
        std::scoped_lock lock{ring_mutex};
        for (Slot& s : ring) {
            DestroyRgbaImage(s.eye[0]);
            DestroyRgbaImage(s.eye[1]);
            s = {};
        }
        latest = in_use = -1;
    }

    void Teardown() {
        if (spv_thread.joinable()) {
            spv_thread.join();
        }
        if (!device) {
            return;
        }
        WaitFence(xr_fence, &xr_in_flight);
        WaitStage();
        DestroyAllEyes();
        DropRing();
        if (mods_loaded) {
            lsfg_modules_free(&mods);
            mods_loaded = false;
        }
        vk.vkDestroyPipeline(device, pipeline, nullptr);
        vk.vkDestroyQueryPool(device, timestamps, nullptr);
        timestamps = VK_NULL_HANDLE;
        vk.vkDestroyFence(device, xr_fence, nullptr);
        vk.vkDestroyFence(device, stage_fence, nullptr);
        vk.vkDestroyCommandPool(device, xr_pool, nullptr);
        vk.vkDestroyCommandPool(device, stage_pool, nullptr);
        vk.vkDestroyDescriptorPool(device, pool, nullptr);
        vk.vkDestroyPipelineLayout(device, layout, nullptr);
        vk.vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
        vk.vkDestroySampler(device, sampler, nullptr);
        vk.vkDestroyRenderPass(device, render_pass, nullptr);
        pipeline = VK_NULL_HANDLE;
        xr_fence = stage_fence = VK_NULL_HANDLE;
        xr_pool = stage_pool = VK_NULL_HANDLE;
        pool = VK_NULL_HANDLE;
        layout = VK_NULL_HANDLE;
        set_layout = VK_NULL_HANDLE;
        sampler = VK_NULL_HANDLE;
        render_pass = VK_NULL_HANDLE;
        device = VK_NULL_HANDLE;
    }
};

FrameGen::FrameGen() : impl(std::make_unique<Impl>()) {}

FrameGen::~FrameGen() {
    Destroy();
}

void FrameGen::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
                    VkDevice device, uint32_t queue_family, VkQueue queue,
                    QueueLock* queue_lock) {
    Destroy();
    Impl& m = *impl;
    m.physical = gpu;
    m.device = device;
    m.queue = queue;
    m.queue_family = queue_family;
    m.queue_lock = queue_lock;
    m.gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    bool ok = m.gdpa != nullptr;
#define PSXR_FG_LOAD(name)                                                                         \
    m.vk.name = reinterpret_cast<PFN_##name>(m.gdpa ? m.gdpa(device, #name) : nullptr);            \
    ok &= m.vk.name != nullptr;
    PSXR_FG_FNS(PSXR_FG_LOAD)
#undef PSXR_FG_LOAD
    auto get_mem = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(instance, "vkGetPhysicalDeviceMemoryProperties"));
    auto get_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        gipa(instance, "vkGetPhysicalDeviceProperties"));
    if (!ok || !get_mem || !get_props) {
        VR_LOG_ERROR("lsfg: no Vulkan functions: Frame Generation is off");
        m.device = VK_NULL_HANDLE;
        return;
    }
    get_mem(gpu, &m.mem_props);
    VkPhysicalDeviceProperties props{};
    get_props(gpu, &props);
    m.ubo_align = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 16u);

    // PSXR: the copy draw's render pass ends in TRANSFER_SRC (the chain's input is copied next).
    VkAttachmentDescription att{};
    att.format = kFormat;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &ref;
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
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
    rpci.pSubpasses = &sp;
    rpci.dependencyCount = 2;
    rpci.pDependencies = deps;
    ok &= m.vk.vkCreateRenderPass(device, &rpci, nullptr, &m.render_pass) == VK_SUCCESS;
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxAnisotropy = 1.0f;
    ok &= m.vk.vkCreateSampler(device, &sci, nullptr, &m.sampler) == VK_SUCCESS;
    const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                               VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 1;
    dslci.pBindings = &binding;
    ok &= m.vk.vkCreateDescriptorSetLayout(device, &dslci, nullptr, &m.set_layout) == VK_SUCCESS;
    const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(CopyPush)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &m.set_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &range;
    ok &= m.vk.vkCreatePipelineLayout(device, &plci, nullptr, &m.layout) == VK_SUCCESS;
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 2;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &size;
    ok &= m.vk.vkCreateDescriptorPool(device, &dpci, nullptr, &m.pool) == VK_SUCCESS;
    if (ok) {
        const VkDescriptorSetLayout ls[2] = {m.set_layout, m.set_layout};
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = m.pool;
        dsai.descriptorSetCount = 2;
        dsai.pSetLayouts = ls;
        ok &= m.vk.vkAllocateDescriptorSets(device, &dsai, m.sets) == VK_SUCCESS;
    }
    // A command pool, buffer and fence for each thread (the core's: Stage; the XR thread's).
    for (auto [pool, cmd, fence] : {std::tuple{&m.stage_pool, &m.stage_cmd, &m.stage_fence},
                                    std::tuple{&m.xr_pool, &m.xr_cmd, &m.xr_fence}}) {
        VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpci.queueFamilyIndex = queue_family;
        ok &= m.vk.vkCreateCommandPool(device, &cpci, nullptr, pool) == VK_SUCCESS;
        if (ok) {
            VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            cbai.commandPool = *pool;
            cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cbai.commandBufferCount = 1;
            ok &= m.vk.vkAllocateCommandBuffers(device, &cbai, cmd) == VK_SUCCESS;
        }
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        ok &= m.vk.vkCreateFence(device, &fci, nullptr, fence) == VK_SUCCESS;
    }
    if (!ok) {
        VR_LOG_ERROR("lsfg: the frame generation pass could not be made");
        m.Teardown();
        return;
    }
    m.spv_thread = std::thread([&m] {
        m.spv_vert = Post::CompileGLSL(Post::BuiltinVertSource(), Post::ShaderStage::Vertex);
        m.spv_frag = Post::CompileGLSL(Post::BuiltinFragSource(Post::PostShaderId::Off),
                                       Post::ShaderStage::Fragment);
        m.spv_ready.store(true, std::memory_order_release);
    });
    m.gpu_supported = m.CheckDeviceCaps(gipa, instance);
    const char* trace = std::getenv("PSXR_LSFG_TRACE");
    m.trace = trace && trace[0] == '1';
    {
        auto get_queues = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
            gipa(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
        uint32_t nq = 0;
        get_queues(gpu, &nq, nullptr);
        std::vector<VkQueueFamilyProperties> qf(nq);
        get_queues(gpu, &nq, qf.data());
        if (queue_family < nq && qf[queue_family].timestampValidBits > 0) {
            VkQueryPoolCreateInfo qpci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qpci.queryCount = 3;
            if (m.vk.vkCreateQueryPool(device, &qpci, nullptr, &m.timestamps) == VK_SUCCESS) {
                m.timestamp_period = props.limits.timestampPeriod;
            } else {
                m.timestamps = VK_NULL_HANDLE;
            }
        }
    }
    m.init_done = true;
}


void FrameGen::Stage(const CoreFrame& in, uint32_t mode) {
    Impl& m = *impl;
    if (!FrameGenEnabled(mode) || !m.init_done || !m.gpu_supported ||
        !m.stage_wanted.load(std::memory_order_relaxed) || !in.HasPicture() ||
        in.color.image == VK_NULL_HANDLE || !m.EnsurePipeline()) {
        return;
    }
    if (m.have_staged && in.picture == m.last_staged) {
        return; // the same picture again: nothing new for the chain
    }
    const bool stereo = in.stereo && !in.eye_rect[1].Empty();
    const ScreenImage* sources[2] = {&in.ImageOf(Eye::Left), &in.ImageOf(Eye::Right)};
    const PixelRect rects[2] = {in.RectOf(Eye::Left), in.RectOf(Eye::Right)};
    // Azahar: a mono core or identical eye views: one chain, mirrored to the other eye.
    const bool same_input = !stereo || (sources[0]->image == sources[1]->image &&
                                        rects[0].x == rects[1].x && rects[0].y == rects[1].y &&
                                        rects[0].width == rects[1].width &&
                                        rects[0].height == rects[1].height);
    const int n_eyes = same_input ? 1 : 2;
    const uint32_t w = std::max(rects[0].width, n_eyes == 2 ? rects[1].width : 0u);
    const uint32_t h = std::max(rects[0].height, n_eyes == 2 ? rects[1].height : 0u);
    if (w < 32 || h < 32 || !m.WaitStage()) {
        return;
    }
    int s = -1;
    {
        std::scoped_lock lock{m.ring_mutex};
        for (int i = 0; i < kSlots && s < 0; i++) {
            if (i != m.latest && i != m.in_use) {
                s = i;
            }
        }
    }
    Slot& slot = m.ring[static_cast<std::size_t>(s)];
    for (int e = 0; e < n_eyes; e++) {
        GpuImage& img = slot.eye[e];
        if (img.width != w || img.height != h) {
            m.DestroyRgbaImage(img); // free: neither thread's GPU work reads it any more
            if (!m.CreateRgbaImage(w, h,
                                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                       VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                       VK_IMAGE_USAGE_SAMPLED_BIT,
                                   false, true, img)) {
                return;
            }
        }
    }
    VkImageView views[2] = {};
    VkImageLayout read_layout[2] = {};
    for (int e = 0; e < n_eyes; e++) {
        if (sources[e]->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
            !(views[e] = m.SourceView(*sources[e]))) {
            return;
        }
        read_layout[e] = ReadInPlace(sources[e]->layout) ? sources[e]->layout
                                                         : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    VkCommandBuffer cb = m.stage_cmd;
    m.vk.vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    m.vk.vkBeginCommandBuffer(cb, &cbbi);
    for (int e = 0; e < n_eyes; e++) {
        const ScreenImage& src = *sources[e];
        const bool again = e == 1 && sources[1]->image == sources[0]->image;
        if (!again) { // the picture's writes before this read, in a layout it can be read in
            m.Barrier(cb, src.image, src.layout, read_layout[e], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                      VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_SHADER_READ_BIT, src.layer);
        }
        m.StageEye(slot.eye[e], e, views[e], read_layout[e], rects[e]);
    }
    for (int e = 0; e < n_eyes; e++) {
        const ScreenImage& src = *sources[e];
        if (!(e == 1 && sources[1]->image == sources[0]->image) && !ReadInPlace(src.layout)) {
            m.Barrier(cb, src.image, read_layout[e], src.layout,
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                      VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, src.layer);
        }
    }
    m.vk.vkEndCommandBuffer(cb);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    m.vk.vkResetFences(m.device, 1, &m.stage_fence);
    if (m.queue_lock->With([&] { return m.vk.vkQueueSubmit(m.queue, 1, &si, m.stage_fence); }) !=
        VK_SUCCESS) {
        VR_LOG_ERROR("lsfg: vkQueueSubmit (stage) failed");
        return;
    }
    m.stage_in_flight = true;
    m.have_staged = true;
    m.last_staged = in.picture;
    slot.width = w;
    slot.height = h;
    slot.stereo = !same_input;
    slot.aspect = in.aspect > 0.1f ? in.aspect : 4.0f / 3.0f;
    slot.scale = in.color.scale;
    std::scoped_lock lock{m.ring_mutex};
    m.latest = s; // a staged one not taken yet is replaced: the XR thread wants the newest
}

bool FrameGen::Refresh(int64_t now_ns, uint32_t mode, uint32_t flow_pct, float display_hz,
                       Shown* out) {
    Impl& m = *impl;
    std::scoped_lock xr_lock{m.xr_mutex};
    if (!FrameGenEnabled(mode)) {
        m.stage_wanted = false;
        if (m.eyes[0].chain || m.eyes[1].chain) {
            m.WaitFence(m.xr_fence, &m.xr_in_flight);
            m.DestroyAllEyes();
        }
        m.rate_counter.Reset();
        SetFrameGenLiveStats(0, 0);
        SetState(FrameGenState::Off);
        return false;
    }
    if (!m.init_done || !m.gpu_supported) {
        m.stage_wanted = false;
        m.rate_counter.Reset();
        SetFrameGenLiveStats(0, 0);
        SetState(m.init_done ? FrameGenState::UnsupportedGpu : FrameGenState::Off);
        return false;
    }
    if (!m.EnsureModulesLoaded(now_ns)) {
        m.stage_wanted = false;
        m.rate_counter.Reset();
        SetFrameGenLiveStats(0, 0);
        return false;
    }
    m.stage_wanted = true;
    // The last refresh's GPU work is done before its images are written again.
    if (!m.WaitFence(m.xr_fence, &m.xr_in_flight)) {
        SetState(FrameGenState::Error);
        return false;
    }
    m.ReadTimes();
    bool new_frame = false;
    // PSXR (extends Azahar): placed frames show on every show_k-th refresh; a new game frame is
    // taken only on one (its frames replace the ones a refresh between would keep).
    const bool show_refresh = !m.placed || m.show_k <= 1 || m.refreshes % m.show_k == 0;
    m.refreshes++;
    {
        std::scoped_lock lock{m.ring_mutex};
        if (m.latest >= 0 && show_refresh) {
            m.in_use = std::exchange(m.latest, -1); // the one before is free (its reads are done)
            new_frame = true;
        }
    }
    if (m.in_use < 0) {
        return false; // nothing staged yet
    }
    Slot& slot = m.ring[static_cast<std::size_t>(m.in_use)];
    const int n_eyes = slot.stereo ? 2 : 1;
    if (n_eyes == 1 && m.eyes[1].chain) {
        m.DestroyEye(m.eyes[1]);
    }
    bool ready_chains = true;
    for (int e = 0; e < n_eyes && new_frame; e++) {
        ready_chains &= m.EnsureEye(m.eyes[e], slot.width, slot.height, flow_pct);
    }
    for (int e = 0; e < n_eyes; e++) {
        ready_chains &= m.eyes[e].chain != nullptr && m.eyes[e].width == slot.width &&
                        m.eyes[e].height == slot.height;
    }
    const auto show_staged = [&] {
        // A chain waiting for its rebuild (a new size): the staged picture as it is.
        for (int e = 0; e < 2; e++) {
            const GpuImage& img = slot.eye[n_eyes == 2 ? e : 0];
            out->image[e] = img.image;
            out->view[e] = img.unorm_view;
        }
        out->layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        out->width = slot.width;
        out->height = slot.height;
        out->stereo = slot.stereo;
        out->aspect = slot.aspect;
        out->scale = slot.scale;
        out->generated = false;
        return true;
    };
    if (!ready_chains) {
        if (!m.eyes[0].chain) {
            SetState(FrameGenState::Error);
        }
        return show_staged();
    }
    if (new_frame) {
        // One decision for both eyes (Azahar's per-eye pacers get the same input anyway).
        int ngen = std::clamp(m.pacer.OnGameFrame(now_ns, mode, display_hz), 0,
                              static_cast<int>(kFrameGenMaxGenerations));
        // ---- PSXR (extends Azahar): an uneven cadence places the frames at the refreshes ----
        m.arrivals++;
        {
            const double interval = static_cast<double>(m.pacer.interval_ns);
            const double fps = 1e9 / interval;
            const double out_hz = OutputHz(mode, fps, display_hz);
            // Hysteresis: a score over the last game frames (the arrival times are seen at
            // refreshes, so the measured rate wobbles), switching only when most of about a
            // second's worth agree: a hitch never takes an even game off Azahar's placement, and
            // a little tolerance keeps a game near 30 or 60 even.
            const bool uneven = !EvenCadence(fps, out_hz, display_hz, 0.12);
            m.cadence_score = std::clamp(m.cadence_score + (uneven ? 1 : -1), -30, 30);
            if (m.trace) {
                VR_LOG_INFO("lsfg trace: arrival %.2f fps, %.1f out at %.1f Hz: %s, score %d",
                            fps, out_hz, static_cast<double>(display_hz),
                            uneven ? "uneven" : "even", m.cadence_score);
            }
            if ((!m.placed && m.cadence_score >= 20) || (m.placed && m.cadence_score <= -20)) {
                m.placed = !m.placed;
                VR_LOG_INFO("lsfg: %.1f fps to %.0f a second at %.0f Hz: %s", fps, out_hz,
                            static_cast<double>(display_hz),
                            m.placed ? "frames placed at the refreshes"
                                     : "Azahar's placement");
            }
            if (m.placed && display_hz > 1.0f) {
                const double refresh_ns = 1e9 / display_hz;
                // Every k-th refresh shows a new frame (60 at 120 Hz: every other). A rate that is
                // no whole number of refreshes (90 at 120 Hz, the runtime keeping 120) gets one a
                // refresh: up to the target is up to the headset's rate there.
                const double per = display_hz / out_hz;
                m.show_k = std::max(1, static_cast<int>(std::lround(per)));
                if (std::fabs(per - m.show_k) >= 0.05) {
                    m.show_k = 1;
                }
                const double show_ns = m.show_k * refresh_ns;
                m.placed_ngen = m.placer.OnArrival(now_ns, m.arrivals, interval, show_ns,
                                                   0.5 * refresh_ns, m.placed_alpha,
                                                   LSFG_MAX_GENERATIONS);
                ngen = m.placed_ngen;
                for (int e = 0; e < n_eyes; e++) { // the last submit is done: the blocks are free
                    for (int g = 0; g < ngen; g++) {
                        lsfg_chain_set_timestamp(m.eyes[e].chain, static_cast<size_t>(ngen),
                                                 static_cast<size_t>(g), m.placed_alpha[g]);
                    }
                }
            } else {
                m.placer.Reset();
                // Azahar's times again (a placed run may have moved this slot's).
                for (int e = 0; e < n_eyes; e++) {
                    for (int g = 0; g < ngen; g++) {
                        lsfg_chain_set_timestamp(m.eyes[e].chain, static_cast<size_t>(ngen),
                                                 static_cast<size_t>(g),
                                                 static_cast<float>(g + 1) /
                                                     static_cast<float>(ngen + 1));
                    }
                }
            }
        }
        VkCommandBuffer cb = m.xr_cmd;
        m.vk.vkResetCommandBuffer(cb, 0);
        VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        m.vk.vkBeginCommandBuffer(cb, &cbbi);
        m.timed = m.timestamps != VK_NULL_HANDLE;
        if (m.timed) {
            m.vk.vkCmdResetQueryPool(cb, m.timestamps, 0, 3);
            m.vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m.timestamps, 0);
        }
        for (int e = 0; e < n_eyes; e++) {
            m.IngestEye(m.eyes[e], slot.eye[e]);
        }
        if (m.timed) {
            m.vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m.timestamps, 1);
        }
        const bool gens = m.eyes[0].count >= 1 && ngen > 0; // GenerateEye's own test
        for (int e = 0; e < n_eyes; e++) {
            m.GenerateEye(m.eyes[e], ngen);
        }
        if (m.timed) {
            m.vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m.timestamps, 2);
        }
        m.timed_gens = gens ? ngen : 0;
        m.vk.vkEndCommandBuffer(cb);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        m.vk.vkResetFences(m.device, 1, &m.xr_fence);
        if (m.queue_lock->With([&] { return m.vk.vkQueueSubmit(m.queue, 1, &si, m.xr_fence); }) !=
            VK_SUCCESS) {
            VR_LOG_ERROR("lsfg: vkQueueSubmit failed");
            SetState(FrameGenState::Error);
            m.DestroyAllEyes(); // its history is broken
            return show_staged();
        }
        m.xr_in_flight = true;
    }
    SetState(FrameGenState::Active);

    // Azahar's slot pick, once for both eyes.
    const EyeChain& e0 = m.eyes[0];
    const EyeChain& e1 = m.eyes[n_eyes == 2 ? 1 : 0];
    const int cur_ngen = m.pacer.cur_ngen;
    const bool ready = e0.count >= 2 && cur_ngen > 0 && e0.out[0].initialized &&
                       e1.out[0].initialized;
    // PSXR: the slot for the middle of this refresh, not its start. The XR thread sees a new
    // picture at a refresh, so `now` and the arrival are both refresh-aligned; at exactly two
    // refreshes a slot (60 -> 120) Azahar's floor lands on the boundary and timing noise picks the
    // slot before about half the time (a frame shown twice, the next one skipped).
    const int64_t half_refresh = display_hz > 1.0f ? static_cast<int64_t>(0.5e9 / display_hz) : 0;
    int pick = m.pacer.PickSlot(now_ns + half_refresh, ready);
    int slots = cur_ngen;
    if (m.placed) {
        // PSXR (extends Azahar): the frame made for this refresh's content time (the latest one
        // at or before it: a refresh between two show refreshes keeps the last one).
        slots = m.placed_ngen;
        const double a = m.placer.AlphaNow(now_ns, m.arrivals, static_cast<double>(half_refresh));
        const double margin = static_cast<double>(half_refresh) / m.placer.interval_ns;
        pick = slots; // the real frame
        if (a < 0.999 && slots > 0 && e0.count >= 2) {
            pick = 0;
            for (int g = 0; g < slots; g++) {
                if (m.placed_alpha[g] <= a + margin) {
                    pick = g;
                }
            }
        }
        if (!show_refresh) {
            pick = std::min(m.last_pick, slots); // between two show refreshes: the same frame
        }
        m.last_pick = pick;
    }
    const bool is_gen = (m.placed ? e0.count >= 2 : ready) && pick < slots &&
                        e0.out[static_cast<std::size_t>(pick)].initialized &&
                        e1.out[static_cast<std::size_t>(pick)].initialized;
    if (is_gen || e0.real_cur.initialized) {
        if (m.rate_counter.NotePresented(now_ns, e0.count, is_gen ? pick : slots, is_gen)) {
            SetFrameGenLiveStats(m.rate_counter.published.generated_fps,
                                 m.rate_counter.published.total_fps);
            if (++m.stats_windows % 5 == 1) {
                VR_LOG_INFO("lsfg: %u frames/s shown, %u generated, %d per game frame, %u chain "
                            "builds; GPU %.2f ms a game frame for the flow, %.2f ms a generated "
                            "frame (%s)%s",
                            m.rate_counter.published.total_fps,
                            m.rate_counter.published.generated_fps, slots, m.chain_builds,
                            m.timed_frames ? m.ms_shared / m.timed_frames : -1.0,
                            m.timed_gen_frames ? m.ms_gen / m.timed_gen_frames : -1.0,
                            n_eyes == 2 ? "both eyes" : "one picture",
                            m.placed ? "; placed at the refreshes" : "");
                m.ms_shared = m.ms_gen = 0.0;
                m.timed_frames = m.timed_gen_frames = 0;
            }
        }
    }
    if (m.trace) { // PSXR_LSFG_TRACE=1: a line a refresh (testing: spacing, slots)
        // The content time shown (game frames since the start; placed frames: their own time).
        // (count frames are in: the newest is count - 1, a generated one is after count - 2)
        const double at = is_gen ? static_cast<double>(e0.count) - 2.0 +
                                       (m.placed ? m.placed_alpha[pick]
                                                 : static_cast<double>(pick + 1) / (slots + 1))
                                 : static_cast<double>(e0.count) - 1.0;
        VR_LOG_INFO("lsfg trace: t=%.3f ms frame %llu slot %d of %d %s at %.4f",
                    static_cast<double>(now_ns) * 1e-6, static_cast<unsigned long long>(e0.count),
                    is_gen ? pick : slots, slots + 1, is_gen ? "generated" : "real", at);
    }
    if (!is_gen && !e0.real_cur.initialized) {
        return show_staged();
    }
    const EyeChain* chains[2] = {&e0, &e1};
    for (int e = 0; e < 2; e++) {
        const GpuImage& img = is_gen ? chains[e]->out[static_cast<std::size_t>(pick)]
                                     : chains[e]->real_cur;
        out->image[e] = img.image;
        out->view[e] = img.unorm_view;
    }
    out->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    out->width = slot.width;
    out->height = slot.height;
    out->stereo = slot.stereo;
    out->aspect = slot.aspect;
    out->scale = slot.scale;
    out->generated = is_gen;
    return true;
}

void FrameGen::Reset() {
    Impl& m = *impl;
    std::scoped_lock xr_lock{m.xr_mutex};
    if (!m.device) {
        return;
    }
    m.WaitFence(m.xr_fence, &m.xr_in_flight);
    m.WaitStage();
    m.DestroyAllEyes();
    m.WaitQueueIdle(); // the screen may still read a staged image
    m.DropRing();
    m.have_staged = false;
    m.rate_counter.Reset();
}

void FrameGen::Destroy() {
    if (!impl) {
        return;
    }
    std::scoped_lock xr_lock{impl->xr_mutex};
    impl->Teardown();
    impl->init_done = false;
    impl->gpu_supported = false;
    impl->next_dll_probe_ns = 0;
    impl->have_staged = false;
    impl->stage_wanted = false;
    impl->rate_counter.Reset();
    SetFrameGenLiveStats(0, 0);
    SetState(FrameGenState::Off);
}

} // namespace PSXR::VR::FrameGen
