// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR: Eye-Tracked Convergence's reads of the game's 3D where the eyes look (eye_convergence.h):
// one pass over a row of 2 (Z-Buffer 3D: shaders/gaze_depth.frag, Azahar VR's convergence probe) or
// kMatchSteps pixels (Geometry 3D: shaders/gaze_match.frag), copied to a buffer the CPU reads once
// the GPU is done with it. Nobody waits: one probe on its way at a time, its fence only asked. The
// images, pipelines and buffer are made at the first probe, so a player who never turns the row on
// has none of it.
//
// The core's thread (Runtime::SubmitFrame).

#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

#include "vr/core_frame.h"
#include "vr/queue_lock.h"
#include "vr/stereo/depth_shift_pass.h"
#include "vr/stereo/eye_convergence.h"

namespace PSXR::VR {

class GazeProbe {
public:
    GazeProbe() = default;
    ~GazeProbe();
    GazeProbe(const GazeProbe&) = delete;
    GazeProbe& operator=(const GazeProbe&) = delete;

    /// Kept for the first probe; makes nothing.
    void Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock);
    void Shutdown();
    /// Waits for the probe on its way (a core stops, a session ends) and forgets it all.
    void Reset();

    /// Before the frame's eyes are made: takes a probe that finished and moves the convergence a
    /// picture on. Returns Z-Buffer 3D's convergence depth (ZBufferSettings::convergence_depth);
    /// Geometry 3D's goes to EyeConvergence::SetLive. `zbuffer`: Z-Buffer 3D is on.
    float Follow(const CoreFrame& frame, bool zbuffer);
    /// After the frame's own passes were submitted (they waited on its semaphores): the next
    /// probe, if none is on its way.
    void Start(const CoreFrame& frame);
    /// Something to do: the row is on, or it is still on its way back to rest.
    bool Active() const { return EyeConvergence::On() || !follower.AtRest() || in_flight; }

private:
    struct Fns;
    struct Target {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        uint32_t width = 0;
    };
    bool Make();
    bool MakeTarget(Target& target, uint32_t width, const uint32_t* code, size_t bytes,
                    VkShaderModule vert);
    void Free();
    VkImageView ViewOf(const ScreenImage& image, bool depth_aspect);
    void DropViews();
    bool Take(EyeConvergence::Probe* out);

    PFN_vkGetInstanceProcAddr gipa = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    QueueLock* queue_lock = nullptr;
    Fns* vk = nullptr;
    bool made = false, failed = false;

    VkSampler linear = VK_NULL_HANDLE;
    VkSampler nearest = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    Target depth_row, match_row;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory buffer_memory = VK_NULL_HANDLE;
    const float* mapped = nullptr;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    std::vector<VkImageView> views;

    EyeConvergence::Follower::Mode mode{}; ///< of the frame Follow had last
    bool in_flight = false;
    bool flight_depth = false, flight_gazed = false;
    float flight_convergence = 0.0f; ///< Geometry 3D's, as the probed frame was drawn
    float flight_u = 0.5f, flight_v = 0.5f;
    float flight_disparity = 0.0f;   ///< the last one measured, for the trace
    EyeConvergence::Follower follower;
    EyeConvergence::FlatThing flat_thing;
    std::array<float, 3> sent{}; ///< Geometry 3D's convergence of the last frames, newest first
    std::chrono::steady_clock::time_point last{};
    bool logged_on = false;
};

} // namespace PSXR::VR
