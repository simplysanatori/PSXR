// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR vr-menu: the overlays' swapchains (frame_hooks.h), each filled from a CPU picture by a
// buffer copy on the session's queue. Only when a picture changes: a closed menu costs nothing.
// The XR thread only.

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
    /// Copies `pixels` into a new image of `image`'s swapchain (made, or made again for another
    /// size, here). False when nothing could be shown.
    bool Upload(XrSession session, VkFormat format, OverlayImage image, const OverlayPixels& pixels);
    /// The swapchain holding `image`'s last picture, or null.
    XrSwapchain Swapchain(OverlayImage image) const;
    void Size(OverlayImage image, uint32_t* width, uint32_t* height) const;
    /// The swapchains (before xrDestroySession).
    void DestroySwapchains();
    /// Everything Vulkan (before the device goes).
    void Shutdown();

private:
    struct Fns;
    struct Chain {
        XrSwapchain handle = XR_NULL_HANDLE;
        std::vector<VkImage> images;
        uint32_t width = 0, height = 0;
        bool has_image = false;
    };
    bool EnsureStaging(VkDeviceSize size);
    bool EnsureChain(XrSession session, VkFormat format, Chain& chain, uint32_t w, uint32_t h);

    Fns* vk = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    QueueLock* queue_lock = nullptr;
    VkPhysicalDeviceMemoryProperties memory{};
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    VkDeviceSize staging_size = 0;
    void* mapped = nullptr;
    std::array<Chain, kOverlayImages> chains;
};

} // namespace PSXR::VR
