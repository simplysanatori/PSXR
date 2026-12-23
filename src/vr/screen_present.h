// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR VR: the screen pass. Draws a core's picture (vr/core_frame.h) into an image of the screen's
// swapchain: each eye's rectangle of the core's image scaled into its own region of the target,
// sRGB-correct (shaders/screen.frag). One render pass per call, submitted on its own (Frame
// lesson: submit per major pass, with the pass-end barrier in the render pass's external
// dependency), under the shared queue lock, with a fence the caller waits on before it releases
// the swapchain image (Azahar's rule: an image goes to the runtime only once its fence signalled).
//
// One draw in flight at a time: Record waits for the last one's fence first, so one command
// buffer, one fence and one pair of descriptor sets do. The core's thread records; the release
// thread waits (vr/session.h).

#pragma once

#include <cstdint>
#include <map>
#include <vector>

#include "vr/core_frame.h"
#include "vr/queue_lock.h"

namespace PSXR::VR {

class ScreenPresenter {
public:
    struct Region {
        float x = 0, y = 0, w = 1, h = 1; ///< of the target, 0..1
    };

    ScreenPresenter() = default;
    ~ScreenPresenter();
    ScreenPresenter(const ScreenPresenter&) = delete;
    ScreenPresenter& operator=(const ScreenPresenter&) = delete;

    bool Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock);
    void Shutdown();

    /// The images of a target swapchain (views and framebuffers are made for them); `format` is the
    /// swapchain's, `layers` its array size (1, or 2: an eye a layer). Forget drops what was made for
    /// them (the swapchain is going).
    bool AddTargets(const std::vector<VkImage>& images, VkFormat format, uint32_t width,
                    uint32_t height, uint32_t layers = 1);
    void ForgetTargets(const std::vector<VkImage>& images);

    /// Draws `frame` into `target` (an image given to AddTargets, in COLOR_ATTACHMENT_OPTIMAL as
    /// OpenXR hands them out, and left so): the left (or only) eye into `regions[0]`, the right
    /// eye into `regions[1]` when `stereo`. A target of two layers takes each eye whole into its own
    /// layer instead (the regions are not used; a mono picture: layer 0). Submits; Wait() before the
    /// image is released.
    bool Draw(const CoreFrame& frame, VkImage target, const Region regions[2], bool stereo);
    /// Waits for the last Draw's GPU work (the release thread). True when it finished.
    bool Wait(uint64_t timeout_ns = 2'000'000'000ull);
    /// Waits, then frees the views made for the core's images.
    void Idle();

private:
    struct Target {
        VkImageView view[2] = {};               ///< one a layer
        VkFramebuffer framebuffer[2] = {};
        VkFormat format = VK_FORMAT_UNDEFINED;
        uint32_t width = 0, height = 0;
        uint32_t layers = 1;
    };
    void DestroyTarget(Target& t);
    struct Fns;

    VkRenderPass RenderPassFor(VkFormat format);
    VkPipeline PipelineFor(VkFormat format);
    VkImageView SourceView(const ScreenImage& image);
    void FreeFrameViews();

    Fns* vk = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    QueueLock* queue_lock = nullptr;

    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[2] = {};
    VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool in_flight = false;
    int64_t test_done_ns = 0; ///< test_gpu.h

    std::map<VkFormat, VkRenderPass> render_passes;
    std::map<VkFormat, VkPipeline> pipelines;
    std::map<VkImage, Target> targets;
    std::vector<VkImageView> frame_views; ///< made for the core's images this draw
};

} // namespace PSXR::VR
