// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: copied from Azahar VR src/video_core/vulkan_hooks.h (b10dbbfca): VulkanHooks only.
// Azahar's XrScreenSink (its renderer's three screens) is replaced by vr/core_frame.h's
// CoreFrameSink; the hooks take PSXR's namespace and the module's own Vulkan include.

// AzaharFrame: seams between the Vulkan renderer and an OpenXR frontend.
//
// VulkanHooks: the OpenXR runtime has to make the VkInstance and VkDevice
// (XR_KHR_vulkan_enable2). The frontend makes them once per process, from the
// create infos the emulator builds itself, and every later user (one per game boot,
// or each libretro core) adopts the same handles without owning them.
//
// PSXR: the libretro host builds the create infos (the union of what the cores need,
// vr/libretro/shared_device.h); PCSX2's GS in pcsx2-qt will ask through the same hooks.

#pragma once

#include <cstdint>

#include "vr/xr_includes.h"

namespace PSXR::VR {

class VulkanHooks {
public:
    virtual ~VulkanHooks() = default;

    /// Makes (first call) or returns (later calls) the process's VkInstance.
    /// Returns VK_NULL_HANDLE when the instance cannot be made this way.
    virtual VkInstance CreateInstance(PFN_vkGetInstanceProcAddr get_instance_proc_addr,
                                      const VkInstanceCreateInfo& create_info) = 0;

    /// The physical device the runtime wants (VK_NULL_HANDLE: no preference).
    virtual VkPhysicalDevice PickPhysicalDevice(VkInstance instance) = 0;

    /// Makes (first call) or returns (later calls) the process's VkDevice.
    virtual VkDevice CreateDevice(VkPhysicalDevice physical_device,
                                  const VkDeviceCreateInfo& create_info,
                                  uint32_t queue_family_index) = 0;

    /// True for handles made by the hooks: a user must not destroy them.
    virtual bool OwnsInstance(VkInstance instance) const = 0;
    virtual bool OwnsDevice(VkDevice device) const = 0;
};

} // namespace PSXR::VR
