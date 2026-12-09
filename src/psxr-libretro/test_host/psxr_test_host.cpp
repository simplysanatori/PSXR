// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// Headless libretro test host for the PSXR cores. Loads a core with dlopen, makes the Vulkan instance itself,
// lets the core pick its device through negotiation interface v2 (create_device2 + our vkCreateDevice wrapper),
// runs N frames, checks a serialize/unserialize round trip and dumps the last frame to a PNG.
//
//   psxr_test_host <core.so> <game> <system dir> <save dir> <frames> <out.png> [--no-serialize]
//
// Exit code 0 when the core loaded, booted, presented frames and the last one is not black.

#include "libretro.h"

#define VK_NO_PROTOTYPES
#include "vulkan/vulkan.h"

#include "libretro_vulkan.h"

#include <zlib.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <vector>

namespace {

struct Core
{
  void* handle = nullptr;
#define CORE_FUNC(name) decltype(&::name) name = nullptr
  CORE_FUNC(retro_set_environment);
  CORE_FUNC(retro_set_video_refresh);
  CORE_FUNC(retro_set_audio_sample);
  CORE_FUNC(retro_set_audio_sample_batch);
  CORE_FUNC(retro_set_input_poll);
  CORE_FUNC(retro_set_input_state);
  CORE_FUNC(retro_init);
  CORE_FUNC(retro_deinit);
  CORE_FUNC(retro_get_system_info);
  CORE_FUNC(retro_get_system_av_info);
  CORE_FUNC(retro_load_game);
  CORE_FUNC(retro_unload_game);
  CORE_FUNC(retro_run);
  CORE_FUNC(retro_serialize_size);
  CORE_FUNC(retro_serialize);
  CORE_FUNC(retro_unserialize);
#undef CORE_FUNC
};

struct Vk
{
  void* loader = nullptr;
  PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
  PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;
  PFN_vkCreateInstance CreateInstance = nullptr;
  PFN_vkDestroyInstance DestroyInstance = nullptr;
  PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
  PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;
  PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
  PFN_vkCreateDevice CreateDevice = nullptr;
  PFN_vkDestroyDevice DestroyDevice = nullptr;
  PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
  PFN_vkCreateCommandPool CreateCommandPool = nullptr;
  PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
  PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
  PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
  PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
  PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
  PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer = nullptr;
  PFN_vkQueueSubmit QueueSubmit = nullptr;
  PFN_vkQueueWaitIdle QueueWaitIdle = nullptr;
  PFN_vkCreateBuffer CreateBuffer = nullptr;
  PFN_vkDestroyBuffer DestroyBuffer = nullptr;
  PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
  PFN_vkAllocateMemory AllocateMemory = nullptr;
  PFN_vkFreeMemory FreeMemory = nullptr;
  PFN_vkBindBufferMemory BindBufferMemory = nullptr;
  PFN_vkMapMemory MapMemory = nullptr;
  PFN_vkUnmapMemory UnmapMemory = nullptr;
  PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;

  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice gpu = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t queue_family = 0;
  std::mutex queue_mutex;
  uint32_t device_extension_count = 0;
};

struct Host
{
  Core core;
  Vk vk;
  std::string system_dir;
  std::string save_dir;

  retro_hw_render_callback hw = {};
  bool hw_requested = false;
  const retro_hw_render_context_negotiation_interface_vulkan* negotiation = nullptr;
  retro_hw_render_interface_vulkan vk_interface = {};

  retro_vulkan_image last_image = {};
  bool have_image = false;
  unsigned frame_width = 0;
  unsigned frame_height = 0;
  unsigned frames_presented = 0;
  unsigned frames_duped = 0;
  size_t audio_frames = 0;
};

Host s_host;

void Log(const char* fmt, ...)
{
  std::va_list ap;
  va_start(ap, fmt);
  std::fputs("[host] ", stderr);
  std::vfprintf(stderr, fmt, ap);
  std::fputc('\n', stderr);
  va_end(ap);
}

void CoreLog(enum retro_log_level level, const char* fmt, ...)
{
  static const char* names[] = {"debug", "info", "warn", "error"};
  if (level == RETRO_LOG_DEBUG)
    return;
  std::va_list ap;
  va_start(ap, fmt);
  std::fprintf(stderr, "[core:%s] ", names[std::min<int>(level, 3)]);
  std::vfprintf(stderr, fmt, ap);
  va_end(ap);
}

//////////////////////////////////////////////////////////////////////////
// Vulkan
//////////////////////////////////////////////////////////////////////////

bool LoadVulkan()
{
  Vk& vk = s_host.vk;
  vk.loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!vk.loader)
  {
    Log("dlopen(libvulkan.so.1) failed: %s", dlerror());
    return false;
  }

  vk.GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(vk.loader, "vkGetInstanceProcAddr"));
  vk.CreateInstance = reinterpret_cast<PFN_vkCreateInstance>(vk.GetInstanceProcAddr(nullptr, "vkCreateInstance"));
  return vk.GetInstanceProcAddr && vk.CreateInstance;
}

template<typename T>
void LoadInstanceFunc(T& ptr, const char* name)
{
  ptr = reinterpret_cast<T>(s_host.vk.GetInstanceProcAddr(s_host.vk.instance, name));
  if (!ptr)
    Log("missing instance function %s", name);
}

template<typename T>
void LoadDeviceFunc(T& ptr, const char* name)
{
  ptr = reinterpret_cast<T>(s_host.vk.GetDeviceProcAddr(s_host.vk.device, name));
  if (!ptr)
    Log("missing device function %s", name);
}

bool CreateInstance()
{
  Vk& vk = s_host.vk;

  VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "psxr_test_host";
  app.apiVersion = VK_API_VERSION_1_1;
  if (s_host.negotiation && s_host.negotiation->get_application_info)
  {
    if (const VkApplicationInfo* core_app = s_host.negotiation->get_application_info())
    {
      app = *core_app;
      app.apiVersion = std::max<uint32_t>(app.apiVersion, VK_API_VERSION_1_1);
    }
  }

  VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ici.pApplicationInfo = &app;
  if (vk.CreateInstance(&ici, nullptr, &vk.instance) != VK_SUCCESS)
  {
    Log("vkCreateInstance failed");
    return false;
  }

  LoadInstanceFunc(vk.DestroyInstance, "vkDestroyInstance");
  LoadInstanceFunc(vk.EnumeratePhysicalDevices, "vkEnumeratePhysicalDevices");
  LoadInstanceFunc(vk.GetPhysicalDeviceProperties, "vkGetPhysicalDeviceProperties");
  LoadInstanceFunc(vk.GetPhysicalDeviceMemoryProperties, "vkGetPhysicalDeviceMemoryProperties");
  LoadInstanceFunc(vk.CreateDevice, "vkCreateDevice");
  LoadInstanceFunc(vk.GetDeviceProcAddr, "vkGetDeviceProcAddr");

  uint32_t count = 0;
  vk.EnumeratePhysicalDevices(vk.instance, &count, nullptr);
  std::vector<VkPhysicalDevice> gpus(count);
  vk.EnumeratePhysicalDevices(vk.instance, &count, gpus.data());
  if (gpus.empty())
  {
    Log("no Vulkan physical devices");
    return false;
  }

  // PSXR_TEST_GPU picks a device by name substring (e.g. "llvmpipe"), otherwise the first.
  vk.gpu = gpus[0];
  const char* want = std::getenv("PSXR_TEST_GPU");
  for (VkPhysicalDevice gpu : gpus)
  {
    VkPhysicalDeviceProperties props;
    vk.GetPhysicalDeviceProperties(gpu, &props);
    Log("GPU: %s (api %u.%u)", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
        VK_API_VERSION_MINOR(props.apiVersion));
    if (want && std::strstr(props.deviceName, want))
      vk.gpu = gpu;
  }

  VkPhysicalDeviceProperties props;
  vk.GetPhysicalDeviceProperties(vk.gpu, &props);
  Log("using GPU: %s", props.deviceName);
  return true;
}

// What a frontend's wrapper does: take the core's create info, add its own needs, create the device.
VkDevice CreateDeviceWrapper(VkPhysicalDevice gpu, void* opaque, const VkDeviceCreateInfo* create_info)
{
  Vk& vk = s_host.vk;
  Log("core asks for %u device extensions:", create_info->enabledExtensionCount);
  for (uint32_t i = 0; i < create_info->enabledExtensionCount; i++)
    Log("  %s", create_info->ppEnabledExtensionNames[i]);
  vk.device_extension_count = create_info->enabledExtensionCount;

  VkDevice device = VK_NULL_HANDLE;
  const VkResult res = vk.CreateDevice(gpu, create_info, nullptr, &device);
  if (res != VK_SUCCESS)
  {
    Log("vkCreateDevice failed: %d", static_cast<int>(res));
    return VK_NULL_HANDLE;
  }

  vk.device = device;
  return device;
}

void LoadDeviceFunctions()
{
  Vk& vk = s_host.vk;
  LoadDeviceFunc(vk.DestroyDevice, "vkDestroyDevice");
  LoadDeviceFunc(vk.DeviceWaitIdle, "vkDeviceWaitIdle");
  LoadDeviceFunc(vk.CreateCommandPool, "vkCreateCommandPool");
  LoadDeviceFunc(vk.DestroyCommandPool, "vkDestroyCommandPool");
  LoadDeviceFunc(vk.AllocateCommandBuffers, "vkAllocateCommandBuffers");
  LoadDeviceFunc(vk.BeginCommandBuffer, "vkBeginCommandBuffer");
  LoadDeviceFunc(vk.EndCommandBuffer, "vkEndCommandBuffer");
  LoadDeviceFunc(vk.CmdPipelineBarrier, "vkCmdPipelineBarrier");
  LoadDeviceFunc(vk.CmdCopyImageToBuffer, "vkCmdCopyImageToBuffer");
  LoadDeviceFunc(vk.QueueSubmit, "vkQueueSubmit");
  LoadDeviceFunc(vk.QueueWaitIdle, "vkQueueWaitIdle");
  LoadDeviceFunc(vk.CreateBuffer, "vkCreateBuffer");
  LoadDeviceFunc(vk.DestroyBuffer, "vkDestroyBuffer");
  LoadDeviceFunc(vk.GetBufferMemoryRequirements, "vkGetBufferMemoryRequirements");
  LoadDeviceFunc(vk.AllocateMemory, "vkAllocateMemory");
  LoadDeviceFunc(vk.FreeMemory, "vkFreeMemory");
  LoadDeviceFunc(vk.BindBufferMemory, "vkBindBufferMemory");
  LoadDeviceFunc(vk.MapMemory, "vkMapMemory");
  LoadDeviceFunc(vk.UnmapMemory, "vkUnmapMemory");
  LoadDeviceFunc(vk.GetDeviceQueue, "vkGetDeviceQueue");
}

// retro_hw_render_interface_vulkan callbacks.
void SetImage(void* handle, const retro_vulkan_image* image, uint32_t num_semaphores, const VkSemaphore* semaphores,
              uint32_t src_queue_family)
{
  s_host.last_image = *image;
  s_host.have_image = true;
}
uint32_t GetSyncIndex(void* handle)
{
  return 0;
}
uint32_t GetSyncIndexMask(void* handle)
{
  return 1;
}
void SetCommandBuffers(void* handle, uint32_t num_cmd, const VkCommandBuffer* cmd)
{
}
void WaitSyncIndex(void* handle)
{
}
void LockQueue(void* handle)
{
  s_host.vk.queue_mutex.lock();
}
void UnlockQueue(void* handle)
{
  s_host.vk.queue_mutex.unlock();
}
void SetSignalSemaphore(void* handle, VkSemaphore semaphore)
{
}

bool SetupHWContext()
{
  Vk& vk = s_host.vk;
  if (!s_host.negotiation || s_host.negotiation->interface_version < 2 || !s_host.negotiation->create_device2)
  {
    Log("core did not give a v2 negotiation interface with create_device2");
    return false;
  }

  if (!CreateInstance())
    return false;

  retro_vulkan_context context = {};
  if (!s_host.negotiation->create_device2(&context, vk.instance, vk.gpu, VK_NULL_HANDLE, vk.GetInstanceProcAddr,
                                          CreateDeviceWrapper, nullptr))
  {
    Log("core create_device2 failed");
    return false;
  }

  if (context.device != vk.device || vk.device == VK_NULL_HANDLE)
  {
    Log("core returned a device that did not come from our wrapper");
    return false;
  }

  vk.gpu = context.gpu;
  vk.queue = context.queue;
  vk.queue_family = context.queue_family_index;
  LoadDeviceFunctions();
  Log("device created through our wrapper, queue family %u", vk.queue_family);

  retro_hw_render_interface_vulkan& ri = s_host.vk_interface;
  ri.interface_type = RETRO_HW_RENDER_INTERFACE_VULKAN;
  ri.interface_version = RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION;
  ri.handle = &s_host;
  ri.instance = vk.instance;
  ri.gpu = vk.gpu;
  ri.device = vk.device;
  ri.get_device_proc_addr = vk.GetDeviceProcAddr;
  ri.get_instance_proc_addr = vk.GetInstanceProcAddr;
  ri.queue = vk.queue;
  ri.queue_index = vk.queue_family;
  ri.set_image = SetImage;
  ri.get_sync_index = GetSyncIndex;
  ri.get_sync_index_mask = GetSyncIndexMask;
  ri.set_command_buffers = SetCommandBuffers;
  ri.wait_sync_index = WaitSyncIndex;
  ri.lock_queue = LockQueue;
  ri.unlock_queue = UnlockQueue;
  ri.set_signal_semaphore = SetSignalSemaphore;

  if (s_host.hw.context_reset)
    s_host.hw.context_reset();
  return true;
}

void DestroyHWContext()
{
  Vk& vk = s_host.vk;
  if (vk.device)
  {
    vk.DeviceWaitIdle(vk.device);
    if (s_host.hw.context_destroy)
      s_host.hw.context_destroy();
    if (s_host.negotiation && s_host.negotiation->destroy_device)
      s_host.negotiation->destroy_device();
    vk.DestroyDevice(vk.device, nullptr);
    vk.device = VK_NULL_HANDLE;
  }
  if (vk.instance)
  {
    vk.DestroyInstance(vk.instance, nullptr);
    vk.instance = VK_NULL_HANDLE;
  }
}

//////////////////////////////////////////////////////////////////////////
// Readback + PNG
//////////////////////////////////////////////////////////////////////////

bool ReadbackLastImage(std::vector<uint8_t>* rgba, unsigned* out_w, unsigned* out_h)
{
  Vk& vk = s_host.vk;
  if (!s_host.have_image || s_host.frame_width == 0)
    return false;

  const unsigned w = s_host.frame_width;
  const unsigned h = s_host.frame_height;
  const VkImage image = s_host.last_image.create_info.image;
  const VkFormat format = s_host.last_image.create_info.format;
  if (format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_B8G8R8A8_UNORM)
  {
    Log("unexpected image format %d", static_cast<int>(format));
    return false;
  }

  const VkDeviceSize size = static_cast<VkDeviceSize>(w) * h * 4;
  VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bci.size = size;
  bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  VkBuffer buffer;
  if (vk.CreateBuffer(vk.device, &bci, nullptr, &buffer) != VK_SUCCESS)
    return false;

  VkMemoryRequirements req;
  vk.GetBufferMemoryRequirements(vk.device, buffer, &req);
  VkPhysicalDeviceMemoryProperties mp;
  vk.GetPhysicalDeviceMemoryProperties(vk.gpu, &mp);
  uint32_t type = UINT32_MAX;
  for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
  {
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if ((req.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
    {
      type = i;
      break;
    }
  }
  VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, type};
  VkDeviceMemory memory;
  if (type == UINT32_MAX || vk.AllocateMemory(vk.device, &mai, nullptr, &memory) != VK_SUCCESS)
  {
    vk.DestroyBuffer(vk.device, buffer, nullptr);
    return false;
  }
  vk.BindBufferMemory(vk.device, buffer, memory, 0);

  VkCommandPoolCreateInfo cpci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  cpci.queueFamilyIndex = vk.queue_family;
  VkCommandPool pool;
  vk.CreateCommandPool(vk.device, &cpci, nullptr, &pool);
  VkCommandBufferAllocateInfo cbai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool,
                                      VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
  VkCommandBuffer cmd;
  vk.AllocateCommandBuffers(vk.device, &cbai, &cmd);
  VkCommandBufferBeginInfo cbbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk.BeginCommandBuffer(cmd, &cbbi);

  VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.oldLayout = s_host.last_image.image_layout;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                        nullptr, 1, &barrier);

  VkBufferImageCopy region = {};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {w, h, 1};
  vk.CmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);

  barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.newLayout = s_host.last_image.image_layout;
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                        nullptr, 1, &barrier);
  vk.EndCommandBuffer(cmd);

  VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
  si.commandBufferCount = 1;
  si.pCommandBuffers = &cmd;
  {
    std::lock_guard lock(vk.queue_mutex);
    vk.QueueSubmit(vk.queue, 1, &si, VK_NULL_HANDLE);
    vk.QueueWaitIdle(vk.queue);
  }

  void* map;
  vk.MapMemory(vk.device, memory, 0, size, 0, &map);
  rgba->resize(size);
  std::memcpy(rgba->data(), map, size);
  vk.UnmapMemory(vk.device, memory);
  if (format == VK_FORMAT_B8G8R8A8_UNORM)
  {
    for (size_t i = 0; i < rgba->size(); i += 4)
      std::swap((*rgba)[i], (*rgba)[i + 2]);
  }

  vk.DestroyCommandPool(vk.device, pool, nullptr);
  vk.DestroyBuffer(vk.device, buffer, nullptr);
  vk.FreeMemory(vk.device, memory, nullptr);
  *out_w = w;
  *out_h = h;
  return true;
}

void PutBE32(std::vector<uint8_t>& out, uint32_t v)
{
  out.push_back(static_cast<uint8_t>(v >> 24));
  out.push_back(static_cast<uint8_t>(v >> 16));
  out.push_back(static_cast<uint8_t>(v >> 8));
  out.push_back(static_cast<uint8_t>(v));
}

void PutChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data)
{
  PutBE32(out, static_cast<uint32_t>(data.size()));
  const size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), data.begin(), data.end());
  PutBE32(out, static_cast<uint32_t>(crc32(0, out.data() + start, static_cast<uInt>(out.size() - start))));
}

bool WritePNG(const char* path, const std::vector<uint8_t>& rgba, unsigned w, unsigned h)
{
  // RGB, filter 0 on every row.
  std::vector<uint8_t> raw;
  raw.reserve((w * 3 + 1) * h);
  for (unsigned y = 0; y < h; y++)
  {
    raw.push_back(0);
    for (unsigned x = 0; x < w; x++)
    {
      const uint8_t* px = &rgba[(y * w + x) * 4];
      raw.insert(raw.end(), px, px + 3);
    }
  }

  uLongf zsize = compressBound(static_cast<uLong>(raw.size()));
  std::vector<uint8_t> z(zsize);
  if (compress2(z.data(), &zsize, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK)
    return false;
  z.resize(zsize);

  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  std::vector<uint8_t> ihdr;
  PutBE32(ihdr, w);
  PutBE32(ihdr, h);
  ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
  PutChunk(png, "IHDR", ihdr);
  PutChunk(png, "IDAT", z);
  PutChunk(png, "IEND", {});

  FILE* fp = std::fopen(path, "wb");
  if (!fp)
    return false;
  const bool ok = std::fwrite(png.data(), 1, png.size(), fp) == png.size();
  std::fclose(fp);
  return ok;
}

//////////////////////////////////////////////////////////////////////////
// libretro callbacks
//////////////////////////////////////////////////////////////////////////

bool Environment(unsigned cmd, void* data)
{
  switch (cmd)
  {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      static_cast<retro_log_callback*>(data)->log = CoreLog;
      return true;

    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      *static_cast<const char**>(data) = s_host.system_dir.c_str();
      return true;

    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
      *static_cast<const char**>(data) = s_host.save_dir.c_str();
      return true;

    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
      return true;

    case RETRO_ENVIRONMENT_SET_VARIABLES:
      return true;

    case RETRO_ENVIRONMENT_GET_VARIABLE:
    {
      // Defaults unless PSXR_TEST_OPTIONS has "key=value,key=value".
      retro_variable* var = static_cast<retro_variable*>(data);
      static std::vector<std::string> storage;
      const char* opts = std::getenv("PSXR_TEST_OPTIONS");
      if (!opts)
        return false;
      std::string all(opts);
      const std::string key = std::string(var->key) + "=";
      size_t pos = all.find(key);
      if (pos == std::string::npos)
        return false;
      pos += key.size();
      const size_t end = all.find(',', pos);
      storage.push_back(all.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
      var->value = storage.back().c_str();
      return true;
    }

    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
      *static_cast<bool*>(data) = false;
      return true;

    case RETRO_ENVIRONMENT_SET_HW_RENDER:
    {
      const retro_hw_render_callback* cb = static_cast<retro_hw_render_callback*>(data);
      if (cb->context_type != RETRO_HW_CONTEXT_VULKAN)
        return false;
      s_host.hw = *cb;
      s_host.hw_requested = true;
      return true;
    }

    case RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT:
    {
      retro_hw_render_context_negotiation_interface* iface =
        static_cast<retro_hw_render_context_negotiation_interface*>(data);
      if (iface->interface_type != RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN)
        return false;
      iface->interface_version = 2;
      return true;
    }

    case RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE:
    {
      const auto* iface = static_cast<const retro_hw_render_context_negotiation_interface_vulkan*>(data);
      if (iface->interface_type != RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN)
        return false;
      s_host.negotiation = iface;
      return true;
    }

    case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
      *static_cast<const retro_hw_render_interface**>(data) =
        reinterpret_cast<const retro_hw_render_interface*>(&s_host.vk_interface);
      return s_host.vk.device != VK_NULL_HANDLE;

    default:
      return false;
  }
}

void VideoRefresh(const void* data, unsigned width, unsigned height, size_t pitch)
{
  if (data == RETRO_HW_FRAME_BUFFER_VALID)
  {
    s_host.frame_width = width;
    s_host.frame_height = height;
    s_host.frames_presented++;
  }
  else
  {
    s_host.frames_duped++;
  }
}

void AudioSample(int16_t left, int16_t right)
{
  s_host.audio_frames++;
}

size_t AudioSampleBatch(const int16_t* data, size_t frames)
{
  s_host.audio_frames += frames;
  return frames;
}

void InputPoll()
{
}

int16_t InputState(unsigned port, unsigned device, unsigned index, unsigned id)
{
  return 0;
}

bool LoadCore(const char* path)
{
  Core& c = s_host.core;
  c.handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!c.handle)
  {
    Log("dlopen(%s) failed: %s", path, dlerror());
    return false;
  }

  bool ok = true;
#define LOAD(name)                                                                                                     \
  c.name = reinterpret_cast<decltype(c.name)>(dlsym(c.handle, #name));                                                 \
  if (!c.name)                                                                                                         \
  {                                                                                                                    \
    Log("core is missing %s", #name);                                                                                  \
    ok = false;                                                                                                        \
  }
  LOAD(retro_set_environment);
  LOAD(retro_set_video_refresh);
  LOAD(retro_set_audio_sample);
  LOAD(retro_set_audio_sample_batch);
  LOAD(retro_set_input_poll);
  LOAD(retro_set_input_state);
  LOAD(retro_init);
  LOAD(retro_deinit);
  LOAD(retro_get_system_info);
  LOAD(retro_get_system_av_info);
  LOAD(retro_load_game);
  LOAD(retro_unload_game);
  LOAD(retro_run);
  LOAD(retro_serialize_size);
  LOAD(retro_serialize);
  LOAD(retro_unserialize);
#undef LOAD
  return ok;
}

} // namespace

int main(int argc, char* argv[])
{
  if (argc < 7)
  {
    std::fprintf(stderr,
                 "usage: %s <core.so> <game> <system dir> <save dir> <frames> <out.png> [--no-serialize]\n", argv[0]);
    return 2;
  }

  const char* core_path = argv[1];
  const char* game_path = argv[2];
  s_host.system_dir = argv[3];
  s_host.save_dir = argv[4];
  const unsigned frames = static_cast<unsigned>(std::strtoul(argv[5], nullptr, 10));
  const char* out_png = argv[6];
  const bool test_serialize = !(argc > 7 && std::strcmp(argv[7], "--no-serialize") == 0);

  if (!LoadVulkan() || !LoadCore(core_path))
    return 1;

  Core& c = s_host.core;
  c.retro_set_environment(Environment);
  c.retro_set_video_refresh(VideoRefresh);
  c.retro_set_audio_sample(AudioSample);
  c.retro_set_audio_sample_batch(AudioSampleBatch);
  c.retro_set_input_poll(InputPoll);
  c.retro_set_input_state(InputState);
  c.retro_init();

  retro_system_info sysinfo = {};
  c.retro_get_system_info(&sysinfo);
  Log("core: %s %s", sysinfo.library_name, sysinfo.library_version);

  retro_game_info game = {};
  game.path = game_path;
  if (!c.retro_load_game(&game))
  {
    Log("retro_load_game failed");
    return 1;
  }

  if (!s_host.hw_requested || !SetupHWContext())
  {
    Log("HW context setup failed");
    return 1;
  }

  retro_system_av_info av = {};
  c.retro_get_system_av_info(&av);
  Log("av: %ux%u (max %ux%u) aspect %.3f, %.3f fps, %.0f Hz", av.geometry.base_width, av.geometry.base_height,
      av.geometry.max_width, av.geometry.max_height, av.geometry.aspect_ratio, av.timing.fps, av.timing.sample_rate);

  bool serialize_ok = !test_serialize;
  for (unsigned i = 0; i < frames; i++)
  {
    c.retro_run();

    if (test_serialize && i == frames / 2)
    {
      const size_t size = c.retro_serialize_size();
      std::vector<uint8_t> state(size);
      const bool saved = c.retro_serialize(state.data(), size);
      for (unsigned j = 0; j < 30; j++)
        c.retro_run();
      const bool loaded = saved && c.retro_unserialize(state.data(), size);
      serialize_ok = saved && loaded;
      Log("serialize round trip at frame %u: size %zu, save %s, load %s", i, size, saved ? "ok" : "FAILED",
          loaded ? "ok" : "FAILED");
    }
  }

  Log("frames run %u, presented %u, duped %u, audio frames %zu (%.1f per frame)", frames, s_host.frames_presented,
      s_host.frames_duped, s_host.audio_frames,
      frames ? static_cast<double>(s_host.audio_frames) / static_cast<double>(frames) : 0.0);

  int result = 1;
  std::vector<uint8_t> rgba;
  unsigned w = 0, h = 0;
  if (ReadbackLastImage(&rgba, &w, &h))
  {
    size_t lit = 0;
    double sum = 0.0;
    for (size_t i = 0; i < rgba.size(); i += 4)
    {
      const unsigned v = rgba[i] + rgba[i + 1] + rgba[i + 2];
      sum += v;
      lit += (v > 24) ? 1 : 0;
    }
    const size_t pixels = static_cast<size_t>(w) * h;
    Log("last frame %ux%u: %.1f%% non-black pixels, mean %.1f", w, h, 100.0 * lit / pixels, sum / (3.0 * pixels));
    if (WritePNG(out_png, rgba, w, h))
      Log("wrote %s", out_png);
    else
      Log("failed to write %s", out_png);
    result = (lit > pixels / 100 && serialize_ok) ? 0 : 1;
  }
  else
  {
    Log("no frame to read back");
  }

  c.retro_unload_game();
  DestroyHWContext();
  c.retro_deinit();
  Log("result: %s", result == 0 ? "PASS" : "FAIL");
  return result;
}
