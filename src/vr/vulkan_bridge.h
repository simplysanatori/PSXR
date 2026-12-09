// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: copied from Azahar VR src/frame_xr/vulkan_bridge.h (b10dbbfca). No Bootstrap (Azahar
// ran its own Vulkan::Instance through the hooks): PSXR's host hands the create infos in itself.
// Added: the runtime's Vulkan version range and the process's vkGetInstanceProcAddr.

// VulkanHooks through XR_KHR_vulkan_enable2: the runtime makes the VkInstance and VkDevice from
// the host's own create infos, once per process.

#pragma once

#include <functional>
#include <string>
#include <vector>

#include "vr/vulkan_hooks.h"

namespace PSXR::VR {

class VulkanBridge final : public VulkanHooks {
public:
    VulkanBridge(XrInstance instance, XrSystemId system);
    ~VulkanBridge() override;

    /// Checks the runtime's Vulkan version range and pins libvulkan. False: no Vulkan.
    bool Init();

    /// Destroys the device and instance (after the XR session is gone).
    void Destroy();
    /// PSXR: runs in Destroy between the device and the instance (the host's debug messenger,
    /// which reports what was left on the device).
    void SetBeforeInstanceDestroy(std::function<void(VkInstance)> callback) {
        before_instance_destroy = std::move(callback);
    }

    /// AzaharFrame flat2: the XrInstance in use now; the Vulkan instance and device made
    /// through the first stay.
    void SetXr(XrInstance instance_, XrSystemId system_) {
        xr_instance = instance_;
        xr_system = system_;
    }

    /// The process's vkGetInstanceProcAddr (the pinned loader's).
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr() const {
        return gipa;
    }
    /// The highest Vulkan version the runtime takes for the instance (SteamVR and the mock: 1.2),
    /// as a VK_MAKE_API_VERSION value; the instance must not ask for more.
    uint32_t MaxApiVersion() const {
        return max_api_version;
    }

    VkInstance Instance() const {
        return instance;
    }
    VkPhysicalDevice PhysicalDevice() const {
        return physical_device;
    }
    VkDevice Device() const {
        return device;
    }
    uint32_t QueueFamily() const {
        return queue_family;
    }

    VkInstance CreateInstance(PFN_vkGetInstanceProcAddr get_instance_proc_addr,
                              const VkInstanceCreateInfo& create_info) override;
    VkPhysicalDevice PickPhysicalDevice(VkInstance instance) override;
    VkDevice CreateDevice(VkPhysicalDevice physical_device, const VkDeviceCreateInfo& create_info,
                          uint32_t queue_family_index) override;
    bool OwnsInstance(VkInstance instance) const override;
    bool OwnsDevice(VkDevice device) const override;

private:
    XrInstance xr_instance;
    XrSystemId xr_system;
    void* libvulkan = nullptr;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    uint32_t instance_api_version = 0;
    uint32_t max_api_version = VK_API_VERSION_1_0;
    std::vector<std::string> instance_extensions;
    std::vector<std::string> device_extensions;
    uint32_t adoptions = 0;
    std::function<void(VkInstance)> before_instance_destroy;
};

} // namespace PSXR::VR
