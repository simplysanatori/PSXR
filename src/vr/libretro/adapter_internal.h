// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR vr-core: copied from worktrees/duckstation src/psxr-libretro/test_host (8ede0a870); becomes psxr-vrhost.
// PSXR: split from src/vr/host/libretro_test_host.cpp

// What vulkan_device.cpp and libretro_core.cpp share: the one instance and device, the queue lock, the frontend
// options and the log. Not for the host.

#pragma once

#include "libretro_frontend.h"

#include "vr/queue_lock.h"

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace PSXR::Libretro {

void CoreLog(enum retro_log_level level, const char* fmt, ...);

extern std::string s_tag;
extern FrontendOptions s_opt;
extern VR::Runtime* s_xr; // --xr: the VR module's runtime (the host owns it)

//////////////////////////////////////////////////////////////////////////
// Vulkan: one instance, one device
//////////////////////////////////////////////////////////////////////////

struct Vk
{
  void* loader = nullptr;
  PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
  PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;
  PFN_vkCreateInstance CreateInstance = nullptr;
  PFN_vkEnumerateInstanceVersion EnumerateInstanceVersion = nullptr;
  PFN_vkDestroyInstance DestroyInstance = nullptr;
  PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
  PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;
  PFN_vkGetPhysicalDeviceFeatures2 GetPhysicalDeviceFeatures2 = nullptr;
  PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties = nullptr;
  PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
  PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties = nullptr;
  PFN_vkCreateDevice CreateDevice = nullptr;
  PFN_vkCreateDebugUtilsMessengerEXT CreateDebugUtilsMessengerEXT = nullptr;
  PFN_vkDestroyDebugUtilsMessengerEXT DestroyDebugUtilsMessengerEXT = nullptr;

  PFN_vkDestroyDevice DestroyDevice = nullptr;
  PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
  PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
  PFN_vkCreateCommandPool CreateCommandPool = nullptr;
  PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
  PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
  PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
  PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
  PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
  PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer = nullptr;
  PFN_vkQueueSubmit QueueSubmit = nullptr;
  PFN_vkQueueSubmit2 QueueSubmit2 = nullptr;
  PFN_vkQueueSubmit2 QueueSubmit2KHR = nullptr;
  PFN_vkQueueWaitIdle QueueWaitIdle = nullptr;
  PFN_vkCreateBuffer CreateBuffer = nullptr;
  PFN_vkDestroyBuffer DestroyBuffer = nullptr;
  PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
  PFN_vkAllocateMemory AllocateMemory = nullptr;
  PFN_vkFreeMemory FreeMemory = nullptr;
  PFN_vkBindBufferMemory BindBufferMemory = nullptr;
  PFN_vkMapMemory MapMemory = nullptr;
  PFN_vkUnmapMemory UnmapMemory = nullptr;

  uint32_t api_version = VK_API_VERSION_1_1; // instance apiVersion
  uint32_t device_version = VK_API_VERSION_1_1; // min(instance, physical device)
  VkInstance instance = VK_NULL_HANDLE;
  VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
  VkPhysicalDevice gpu = VK_NULL_HANDLE;
  std::set<std::string> available_device_extensions;

  // Shared device (shared mode) or the current core's own device (probe mode).
  VkDevice device = VK_NULL_HANDLE;
  bool device_is_shared = false;
  std::vector<std::string> device_extensions;
  std::vector<std::pair<uint32_t, uint32_t>> device_queues; // family, count
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t queue_family = 0;
  // Recursive: ARMSX2 calls lock_queue, then the vkQueueSubmit it got from us, which locks again.
  PSXR::VR::QueueLock own_queue_lock;
  PSXR::VR::QueueLock* queue_lock = &own_queue_lock; // --xr: the runtime's, shared with the XR thread
  // PSXR qt-cores: the family's second queue, the Flat window's presents (pcsx2-qt): a core's
  // vkDeviceWaitIdle takes its lock too.
  PSXR::VR::QueueLock second_queue_lock;
};
extern Vk s_vk;

struct QueueGuard
{
  QueueGuard() { s_vk.queue_lock->Lock(); }
  ~QueueGuard() { s_vk.queue_lock->Unlock(); }
  QueueGuard(const QueueGuard&) = delete;
  QueueGuard& operator=(const QueueGuard&) = delete;
};

// PSXR qt-cores: every queue of the device, for vkDeviceWaitIdle (the shared one and the second).
struct DeviceGuard
{
  DeviceGuard() { s_vk.second_queue_lock.Lock(); }
  ~DeviceGuard() { s_vk.second_queue_lock.Unlock(); }
  DeviceGuard(const DeviceGuard&) = delete;
  DeviceGuard& operator=(const DeviceGuard&) = delete;
  QueueGuard shared;
};

extern std::map<std::string, unsigned> s_validation_errors;   // per core tag
extern std::map<std::string, unsigned> s_validation_warnings; // per core tag

void LogCreateInfo(const VkDeviceCreateInfo* ci);
// Is a core's device request a subset of the shared device? Returns the number of mismatches.
unsigned CheckRequest(VkPhysicalDevice gpu, const VkDeviceCreateInfo* ci);
void LoadDeviceFunctions();

// get_instance_proc_addr / get_device_proc_addr handed to cores: vkCreateDevice returns the shared device.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HostGetInstanceProcAddr(VkInstance instance, const char* name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HostGetDeviceProcAddr(VkDevice device, const char* name);

// libretro_core.cpp: the device the current core gets (the shared one, or its own in --probe).
VkDevice DeviceForCore(VkPhysicalDevice gpu, const VkDeviceCreateInfo* ci);

} // namespace PSXR::Libretro
