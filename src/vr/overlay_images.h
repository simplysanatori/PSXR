// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR vr-menu: the overlays' swapchains (frame_hooks.h), each filled from a CPU picture by a
// buffer copy on the session's queue. Only when a picture changes: a closed menu costs nothing.
// The XR thread only.
//
// menu-perf: never waits on the XR thread, as Azahar VR's AsyncOverlay (frame_xr/vis/
// async_overlay.h): the copy is submitted with a fence and its image released on a later frame,
// once the fence has signalled (Poll); until then the layer shows the image released before. A
// swapchain image still in use by the runtime is tried again next frame (a zero wait). Each
// swapchain has two staging buffers: a new picture goes into the one no copy reads, so a picture
// is copied once (the newest one wins while a copy is in flight).

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "vr/frame_hooks.h"
#include "vr/queue_lock.h"
#include "vr/xr_includes.h"

namespace PSXR::VR {

class OverlayImages {
public:
    OverlayImages() = default;
    ~OverlayImages();
    OverlayImages(const OverlayImages&) = delete;
    OverlayImages& operator=(const OverlayImages&) = delete;

    bool Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock);
    /// Takes `pixels` (copied before it returns) for `image`'s swapchain (made, or made again for
    /// another size, here) and starts its copy, or queues it behind the one in flight. False when
    /// nothing can be shown.
    bool Upload(XrSession session, VkFormat format, OverlayImage image, const OverlayPixels& pixels);
    /// Makes `image`'s swapchain and both staging buffers for `width` x `height`, their memory
    /// touched, so the first Upload only copies. Shows nothing.
    bool Prepare(XrSession session, VkFormat format, OverlayImage image, uint32_t width,
                 uint32_t height);
    /// Once a frame, before the layers: releases the copies that finished, starts queued ones.
    void Poll();
    /// The swapchain holding `image`'s last released picture, or null.
    XrSwapchain Swapchain(OverlayImage image) const;
    void Size(OverlayImage image, uint32_t* width, uint32_t* height) const;
    /// The swapchains (before xrDestroySession). Waits for a copy in flight (at most 1 s).
    void DestroySwapchains();
    /// Everything Vulkan (before the device goes).
    void Shutdown();

private:
    struct Fns;
    struct Staging {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize size = 0;
        void* mapped = nullptr;
    };
    struct Chain {
        XrSwapchain handle = XR_NULL_HANDLE;
        std::vector<VkImage> images;
        uint32_t width = 0, height = 0;
        bool has_image = false; ///< released at least once since the picture went fresh
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        std::array<Staging, 2> staging;
        int pending = -1;       ///< the staging buffer with a picture to copy, or -1
        int copying = -1;       ///< the staging buffer the copy in flight reads, or -1
        bool acquired = false;  ///< an image acquired, not yet waited for
        uint32_t index = 0;
    };
    bool EnsureStaging(Staging& s, VkDeviceSize size);
    void FreeStaging(Staging& s);
    bool EnsureChain(XrSession session, VkFormat format, Chain& chain, uint32_t w, uint32_t h);
    void DestroyChain(Chain& chain);
    bool Start(Chain& chain, OverlayImage image);
    void Finish(Chain& chain, OverlayImage image, bool wait);

    Fns* vk = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    QueueLock* queue_lock = nullptr;
    VkPhysicalDeviceMemoryProperties memory{};
    VkCommandPool pool = VK_NULL_HANDLE;
    std::array<Chain, kOverlayImages> chains;
};

} // namespace PSXR::VR
