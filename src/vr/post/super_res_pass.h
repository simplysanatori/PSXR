// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
//
// PSXR super resolution: Azahar VR's PostProcess::DrawSuperRes (vk_post_process.cpp,
// fix/super-res-stabilise 3bb6fc016) on PSXR's shared VR host: AMD CAS, SGSR 1 and Azahar's SGSR 2
// (temporal, a history image per eye) over each eye's picture. The Vulkan side follows the PSXR
// Shader pass (post_process.h): plain Vulkan calls, both eyes in one command buffer and one submit
// under the queue lock, a GPU timestamp pair around them, one frame in flight.
//
// Where it runs: before the Shader pass, as in Azahar (the Shader draws over the upscaled
// picture). Its output is a CoreFrame of its own images (one per eye, the same size, `scale` set
// so the Shader pass still finds the console's own pixel size); vr/session.cpp ShadeFrame.

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "vr/core_frame.h"
#include "vr/post/super_res.h"
#include "vr/queue_lock.h"

namespace PSXR::VR::Post {

struct SuperResParams {
    SuperResMode mode = SuperResMode::Off;
    float sharpness = 0.75f; ///< Sharpness, 0..1
};

class SuperResPass {
public:
    SuperResPass();
    ~SuperResPass();
    SuperResPass(const SuperResPass&) = delete;
    SuperResPass& operator=(const SuperResPass&) = delete;

    bool Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock);
    void Shutdown();

    /// Upscales each eye of `in` and submits. True: `out` is the frame to show (this pass's own
    /// images; `in`'s semaphores were waited on and `out` has none). False: nothing was drawn
    /// (Off, or the pass is not ready or failed): show `in`.
    bool Apply(const CoreFrame& in, const SuperResParams& params, CoreFrame* out);

    /// Waits for the last Apply's GPU work, then frees the views made for the core's images.
    void Idle();
    /// SGSR 2 starts its history again (a game stops or starts).
    void ResetHistory();

    /// GPU time of the pass (both eyes), the average since the last call, in ms; -1 when none ran.
    double TakeGpuMs();

private:
    struct Fns;
    struct Image;

    bool Wait();
    bool EnsureTargets(uint32_t width, uint32_t height, bool history);
    VkPipeline Pipeline(SuperResMode mode);
    bool MakeImage(Image& img, uint32_t width, uint32_t height, VkImageUsageFlags usage,
                   bool framebuffer);
    void DestroyImage(Image& img);
    VkShaderModule Module(const std::vector<uint32_t>& spv);
    VkImageView SourceView(const ScreenImage& image);
    void FreeFrameViews();

    Fns* vk = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    QueueLock* queue_lock = nullptr;
    VkPhysicalDeviceMemoryProperties memory_props{};
    float timestamp_period = 0.0f; ///< 0: no timestamps on this queue

    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE; ///< linear, as Azahar's DrawSuperRes
    VkDescriptorSetLayout set_layouts[2] = {}; ///< [0] one picture, [1] SGSR 2: picture + history
    VkPipelineLayout layouts[2] = {};
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[2][2] = {}; ///< [layout][eye]
    VkShaderModule vert = VK_NULL_HANDLE;
    std::array<VkShaderModule, 4> frags{};     ///< by SuperResMode
    std::array<VkPipeline, 4> pipelines{};     ///< by SuperResMode
    std::array<bool, 4> failed{};
    /// The SPIR-V, compiled on spv_thread (Init); read once spv_ready.
    std::thread spv_thread;
    std::atomic<bool> spv_ready{false};
    std::vector<uint32_t> spv_vert;
    std::array<std::vector<uint32_t>, 4> spv_frags{};
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkQueryPool timestamps = VK_NULL_HANDLE;
    bool in_flight = false;
    bool timed = false;
    double gpu_ms_sum = 0.0;
    uint32_t gpu_ms_count = 0;

    std::unique_ptr<Image> eyes[2];    ///< the output, one per eye
    std::unique_ptr<Image> history[2]; ///< SGSR 2: each eye's last output (Azahar's Sgsr2History)
    bool history_valid[2] = {};
    SuperResMode history_mode = SuperResMode::Off;
    std::vector<VkImageView> frame_views;
};

} // namespace PSXR::VR::Post
