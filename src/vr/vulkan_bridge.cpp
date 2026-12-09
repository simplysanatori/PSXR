// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: copied from Azahar VR src/frame_xr/vulkan_bridge.cpp (b10dbbfca); no Bootstrap,
// PSXR's namespace and log, the runtime's maximum Vulkan version kept for the host.

#include <algorithm>

#include "vr/log.h"
#include "vr/platform.h" // AzaharVR: dlopen or LoadLibrary
#include "vr/vulkan_bridge.h"
#include "vr/xr_loader.h"

namespace PSXR::VR {

namespace {

std::vector<std::string> Names(const char* const* names, uint32_t count) {
    std::vector<std::string> out;
    for (uint32_t i = 0; i < count; i++) {
        out.emplace_back(names[i]);
    }
    return out;
}

// Names of `wanted` not in `have`.
std::vector<std::string> Missing(const std::vector<std::string>& have,
                                 const std::vector<std::string>& wanted) {
    std::vector<std::string> out;
    for (const auto& w : wanted) {
        if (std::find(have.begin(), have.end(), w) == have.end()) {
            out.push_back(w);
        }
    }
    return out;
}

std::string Join(const std::vector<std::string>& names) {
    std::string out;
    for (const auto& n : names) {
        out += out.empty() ? n : " " + n;
    }
    return out;
}

} // namespace

VulkanBridge::VulkanBridge(XrInstance instance_, XrSystemId system_)
    : xr_instance{instance_}, xr_system{system_} {}

VulkanBridge::~VulkanBridge() {
    Destroy();
    // libvulkan stays loaded: users may still point into it.
}

bool VulkanBridge::Init() {
    auto& xr = Xr();
    if (!xr.xrGetVulkanGraphicsRequirements2KHR || !xr.xrCreateVulkanInstanceKHR ||
        !xr.xrGetVulkanGraphicsDevice2KHR || !xr.xrCreateVulkanDeviceKHR) {
        VR_LOG_ERROR("xr: the runtime has no XR_KHR_vulkan_enable2 entry points");
        return false;
    }
    XrGraphicsRequirementsVulkan2KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    const XrResult r = xr.xrGetVulkanGraphicsRequirements2KHR(xr_instance, xr_system, &req);
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: xrGetVulkanGraphicsRequirements2KHR: %s", ResultName(r));
        return false;
    }
    VR_LOG_INFO("xr: the runtime takes Vulkan %u.%u to %u.%u",
                static_cast<unsigned>(XR_VERSION_MAJOR(req.minApiVersionSupported)),
                static_cast<unsigned>(XR_VERSION_MINOR(req.minApiVersionSupported)),
                static_cast<unsigned>(XR_VERSION_MAJOR(req.maxApiVersionSupported)),
                static_cast<unsigned>(XR_VERSION_MINOR(req.maxApiVersionSupported)));
    // PSXR: the instance is made at most at this version (SteamVR and the mock refuse more).
    max_api_version =
        VK_MAKE_API_VERSION(0, static_cast<uint32_t>(XR_VERSION_MAJOR(req.maxApiVersionSupported)),
                            static_cast<uint32_t>(XR_VERSION_MINOR(req.maxApiVersionSupported)), 0);
    // Pinned for the whole process: the instance and device made through it outlive every user.
    // AzaharVR: the platform's Vulkan loader (platform.h: libvulkan.so.1, or vulkan-1.dll).
    for (const char* name : Platform::kVulkanLoaders) {
        libvulkan = Platform::OpenLibrary(name);
        if (libvulkan) {
            break;
        }
    }
    if (!libvulkan) {
        VR_LOG_ERROR("xr: no Vulkan loader (%s)", Platform::kVulkanLoaders[0]);
        return false;
    }
    gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        Platform::LibrarySymbol(libvulkan, "vkGetInstanceProcAddr"));
    return gipa != nullptr;
}

VkInstance VulkanBridge::CreateInstance(PFN_vkGetInstanceProcAddr get_instance_proc_addr,
                                        const VkInstanceCreateInfo& create_info) {
    const auto wanted = Names(create_info.ppEnabledExtensionNames, create_info.enabledExtensionCount);
    if (instance != VK_NULL_HANDLE) {
        const auto missing = Missing(instance_extensions, wanted);
        if (!missing.empty()) {
            VR_LOG_WARNING("xr: Vulkan instance reused without the extensions asked for later: %s",
                           Join(missing).c_str());
        }
        return instance;
    }
    if (!gipa) {
        return VK_NULL_HANDLE;
    }
    XrVulkanInstanceCreateInfoKHR info{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    info.systemId = xr_system;
    // The process's own loader entry (pinned), not the caller's copy.
    info.pfnGetInstanceProcAddr = gipa;
    info.vulkanCreateInfo = &create_info;
    VkResult vk_result = VK_SUCCESS;
    VkInstance made = VK_NULL_HANDLE;
    const XrResult r = Xr().xrCreateVulkanInstanceKHR(xr_instance, &info, &made, &vk_result);
    if (XR_FAILED(r) || vk_result != VK_SUCCESS) {
        VR_LOG_ERROR("xr: xrCreateVulkanInstanceKHR: %s (VkResult %d)", ResultName(r),
                     static_cast<int>(vk_result));
        return VK_NULL_HANDLE;
    }
    static_cast<void>(get_instance_proc_addr);
    instance = made;
    instance_extensions = wanted;
    instance_api_version =
        create_info.pApplicationInfo ? create_info.pApplicationInfo->apiVersion : 0;
    VR_LOG_INFO("xr: Vulkan instance made (api %u.%u, extensions: %s)",
                VK_API_VERSION_MAJOR(instance_api_version), VK_API_VERSION_MINOR(instance_api_version),
                Join(wanted).c_str());
    return instance;
}

VkPhysicalDevice VulkanBridge::PickPhysicalDevice(VkInstance instance_) {
    if (instance_ != instance) {
        return VK_NULL_HANDLE;
    }
    if (physical_device == VK_NULL_HANDLE) {
        XrVulkanGraphicsDeviceGetInfoKHR info{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
        info.systemId = xr_system;
        info.vulkanInstance = instance;
        const XrResult r = Xr().xrGetVulkanGraphicsDevice2KHR(xr_instance, &info, &physical_device);
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("xr: xrGetVulkanGraphicsDevice2KHR: %s", ResultName(r));
            physical_device = VK_NULL_HANDLE;
        }
    }
    return physical_device;
}

VkDevice VulkanBridge::CreateDevice(VkPhysicalDevice physical_device_,
                                    const VkDeviceCreateInfo& create_info,
                                    uint32_t queue_family_index) {
    const auto wanted = Names(create_info.ppEnabledExtensionNames, create_info.enabledExtensionCount);
    if (device != VK_NULL_HANDLE) {
        if (physical_device_ != physical_device || queue_family_index != queue_family) {
            VR_LOG_ERROR("xr: a later user asked for another GPU or queue family; it gets no "
                         "device");
            return VK_NULL_HANDLE;
        }
        const auto missing = Missing(device_extensions, wanted);
        if (!missing.empty()) {
            VR_LOG_WARNING("xr: Vulkan device reused without the extensions asked for later: %s",
                           Join(missing).c_str());
        }
        adoptions++;
        VR_LOG_INFO("xr: Vulkan device adopted (%u)", adoptions);
        return device;
    }
    if (physical_device_ != physical_device) {
        VR_LOG_ERROR("xr: Vulkan device asked for a GPU the runtime did not pick");
        return VK_NULL_HANDLE;
    }
    XrVulkanDeviceCreateInfoKHR info{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    info.systemId = xr_system;
    info.pfnGetInstanceProcAddr = gipa;
    info.vulkanPhysicalDevice = physical_device;
    info.vulkanCreateInfo = &create_info;
    VkResult vk_result = VK_SUCCESS;
    VkDevice made = VK_NULL_HANDLE;
    const XrResult r = Xr().xrCreateVulkanDeviceKHR(xr_instance, &info, &made, &vk_result);
    if (XR_FAILED(r) || vk_result != VK_SUCCESS) {
        VR_LOG_ERROR("xr: xrCreateVulkanDeviceKHR: %s (VkResult %d)", ResultName(r),
                     static_cast<int>(vk_result));
        return VK_NULL_HANDLE;
    }
    device = made;
    queue_family = queue_family_index;
    device_extensions = wanted;
    VR_LOG_INFO("xr: Vulkan device made (queue family %u, %zu extensions)", queue_family,
                wanted.size());
    return device;
}

bool VulkanBridge::OwnsInstance(VkInstance instance_) const {
    return instance_ != VK_NULL_HANDLE && instance_ == instance;
}

bool VulkanBridge::OwnsDevice(VkDevice device_) const {
    return device_ != VK_NULL_HANDLE && device_ == device;
}

void VulkanBridge::Destroy() {
    if (!gipa) {
        return;
    }
    if (device != VK_NULL_HANDLE) {
        auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
        auto wait_idle = reinterpret_cast<PFN_vkDeviceWaitIdle>(gdpa(device, "vkDeviceWaitIdle"));
        auto destroy = reinterpret_cast<PFN_vkDestroyDevice>(gdpa(device, "vkDestroyDevice"));
        wait_idle(device);
        destroy(device, nullptr);
        device = VK_NULL_HANDLE;
    }
    if (instance != VK_NULL_HANDLE) {
        if (before_instance_destroy) {
            before_instance_destroy(instance);
        }
        auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(gipa(instance, "vkDestroyInstance"));
        destroy(instance, nullptr);
        instance = VK_NULL_HANDLE;
    }
    physical_device = VK_NULL_HANDLE;
}

} // namespace PSXR::VR
