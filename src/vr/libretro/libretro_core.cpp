// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR vr-core: copied from worktrees/duckstation src/psxr-libretro/test_host (8ede0a870); becomes psxr-vrhost.
// PSXR: split from src/vr/host/libretro_test_host.cpp

// The frontend's core side: one libretro core on its own thread (LibretroCore), its environment, video, audio and
// input callbacks, the HW context on the shared device, RetroArch's teardown order, the signal handlers and
// threads it leaves, and CoreControl. See libretro_frontend.h.

#include "adapter_internal.h"
#include "vr_calls.h"

#include "vr_shared/common/transient_memory.h" // PSXR next-memory
#include "vr/achievements/achievement_words.h"
#include "vr/achievements/achievements.h"
#include "vr/audio/audio_output.h" // PSXR audio
#include "vr/core_frame.h"
#include "vr/dynamic_res.h" // PSXR next-rows: Dynamic Resolution
#include "vr/post/post_shaders.h"
#include "vr/shell/autosave.h" // PSXR next-controls: an autosave's picture
#include "vr/ui/png_write.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <thread>
#include <unistd.h>

namespace PSXR::Libretro {

//////////////////////////////////////////////////////////////////////////
// Logging
//////////////////////////////////////////////////////////////////////////

std::string s_tag = "host";

void Log(const char* fmt, ...)
{
  std::va_list ap;
  va_start(ap, fmt);
  std::fprintf(stderr, "[host:%s] ", s_tag.c_str());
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
  std::fprintf(stderr, "[%s:%s] ", s_tag.c_str(), names[std::min<int>(level, 3)]);
  std::vfprintf(stderr, fmt, ap);
  va_end(ap);
}

//////////////////////////////////////////////////////////////////////////
// Per-core session
//////////////////////////////////////////////////////////////////////////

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
  CORE_FUNC(retro_reset);
  // Optional (cheats, the test host's peek= and poke=): a core without them still runs.
  CORE_FUNC(retro_cheat_reset);
  CORE_FUNC(retro_cheat_set);
  CORE_FUNC(retro_get_memory_data);
  CORE_FUNC(retro_get_memory_size);
#undef CORE_FUNC
};

struct Session
{
  Core core;
  // PSXR qt-cores: the core's disc control (SET_DISK_CONTROL_(EXT_)INTERFACE), a game of several discs.
  retro_disk_control_ext_callback disk = {};
  retro_hw_render_callback hw = {};
  bool hw_requested = false;
  const retro_hw_render_context_negotiation_interface_vulkan* negotiation = nullptr;
  retro_hw_render_interface_vulkan vk_interface = {};
  bool own_device = false; // probe mode: a device made for this core only
  unsigned device_mismatches = 0;
  unsigned destroy_device_calls = 0;

  retro_vulkan_image last_image = {};
  bool have_image = false;
  std::vector<VkSemaphore> image_semaphores; // set_image's, waited once by the screen pass (--xr)
  float aspect = 4.0f / 3.0f;                // the game's shape (av info, SET_GEOMETRY)
  float fps = 0.0f;                          // the core's rate (av info)
  unsigned semaphores_dropped = 0;
  unsigned frame_width = 0, frame_height = 0;
  unsigned frames_presented = 0, frames_duped = 0;
  size_t audio_frames = 0;
  unsigned frame = 0;

  // Options: the core's thread and the menu's, under options_mutex.
  mutable std::mutex options_mutex;
  std::map<std::string, std::string> options;  // host overrides
  std::map<std::string, std::string> defaults; // first value of each SET_VARIABLES entry
  std::vector<CoreOption> option_list;         // SET_VARIABLES as the core gave them
  bool options_changed = false;
  std::vector<std::string> option_storage;

  VrSide vr; // the VR calls' state (vr_calls.h)
  unsigned layers_calls = 0, layers_shown = 0; // PSXR diorama: PSXR_SET_LAYERS
};
Session* s_session = nullptr;
LibretroCore* s_core = nullptr; // the one running
VR::Audio::Output* s_audio = nullptr; // PSXR audio

void SetAudioOutput(VR::Audio::Output* output)
{
  s_audio = output;
}
// The headset's picture numbers go on from one core to the next, so the pacing never takes a new
// game's first picture for the one before again.
std::atomic<uint64_t> s_pictures{0};
constexpr unsigned kAnalogPressFrames = 6; // the Analog button's press: 100 ms at 60 fps

VkDevice DeviceForCore(VkPhysicalDevice gpu, const VkDeviceCreateInfo* ci)
{
  Session& s = *s_session;
  Log("core asks for a device:");
  LogCreateInfo(ci);
  if (s_opt.probe)
  {
    VkDevice device = VK_NULL_HANDLE;
    const VkResult res = s_vk.CreateDevice(gpu, ci, nullptr, &device);
    if (res != VK_SUCCESS)
    {
      Log("vkCreateDevice failed: %d", static_cast<int>(res));
      return VK_NULL_HANDLE;
    }
    s_vk.device = device;
    s_vk.device_is_shared = false;
    s_vk.device_extensions.assign(ci->ppEnabledExtensionNames,
                                  ci->ppEnabledExtensionNames + ci->enabledExtensionCount);
    s.own_device = true;
    return device;
  }

  s.device_mismatches += CheckRequest(gpu, ci);
  Log("returning the shared device (%u mismatches)", s.device_mismatches);
  return s_vk.device;
}

VkDevice CreateDeviceWrapper(VkPhysicalDevice gpu, void* opaque, const VkDeviceCreateInfo* ci)
{
  return DeviceForCore(gpu, ci);
}

// retro_hw_render_interface_vulkan callbacks.
void SetImage(void* handle, const retro_vulkan_image* image, uint32_t num_semaphores, const VkSemaphore* semaphores,
              uint32_t src_queue_family)
{
  Session& s = *s_session;
  if (num_semaphores && !s_xr)
    Log("set_image with %u semaphores (the host does not wait on them yet)", num_semaphores);
  s.image_semaphores.assign(semaphores, semaphores + num_semaphores);
  if (!image)
  {
    s.have_image = false; // the core takes its image back (ARMSX2 does on unload)
    return;
  }
  s.last_image = *image;
  s.have_image = true;
}
uint32_t GetSyncIndex(void*)
{
  return 0;
}
uint32_t GetSyncIndexMask(void*)
{
  return 1;
}
void SetCommandBuffers(void*, uint32_t, const VkCommandBuffer*)
{
}
void WaitSyncIndex(void*)
{
}
void LockQueue(void*)
{
  s_vk.queue_lock->Lock();
}
void UnlockQueue(void*)
{
  s_vk.queue_lock->Unlock();
}
void SetSignalSemaphore(void*, VkSemaphore)
{
}

bool SetupHWContext()
{
  Session& s = *s_session;
  Vk& vk = s_vk;
  retro_vulkan_context context = {};
  const auto* neg = s.negotiation;

  if (neg && neg->get_application_info)
  {
    if (const VkApplicationInfo* app = neg->get_application_info())
      Log("core's application info: %s, api %u.%u (host instance stays %u.%u)", app->pApplicationName ? app->pApplicationName : "?",
          VK_API_VERSION_MAJOR(app->apiVersion), VK_API_VERSION_MINOR(app->apiVersion),
          VK_API_VERSION_MAJOR(vk.api_version), VK_API_VERSION_MINOR(vk.api_version));
  }

  if (neg && neg->interface_version >= 2 && neg->create_device2)
  {
    Log("negotiation v2 (create_device2)");
    if (!neg->create_device2(&context, vk.instance, vk.gpu, VK_NULL_HANDLE, HostGetInstanceProcAddr,
                             CreateDeviceWrapper, nullptr))
    {
      Log("core create_device2 failed");
      return false;
    }
  }
  else if (neg && neg->create_device)
  {
    Log("negotiation v1 (create_device; interface_version %u, create_device2 %s)", neg->interface_version,
        neg->interface_version >= 2 ? "null" : "n/a");
    if (!neg->create_device(&context, vk.instance, vk.gpu, VK_NULL_HANDLE, HostGetInstanceProcAddr, nullptr, 0,
                            nullptr, 0, nullptr))
    {
      Log("core create_device failed");
      return false;
    }
  }
  else
  {
    Log("no negotiation interface: handing over the shared device directly");
    if (s_opt.probe)
    {
      Log("--probe needs a negotiating core");
      return false;
    }
    context.gpu = vk.gpu;
    context.device = vk.device;
    context.queue = vk.queue;
    context.queue_family_index = vk.queue_family;
  }

  if (context.device != vk.device || vk.device == VK_NULL_HANDLE)
  {
    Log("FAIL: core returned device %p, not the frontend's %p", (void*)context.device, (void*)vk.device);
    return false;
  }
  if (s.own_device)
  {
    LoadDeviceFunctions();
    vk.queue = context.queue;
    vk.queue_family = context.queue_family_index;
  }
  else if (context.queue != vk.queue)
  {
    Log("note: core's queue %p is not the host's queue 0 %p (family %u vs %u)", (void*)context.queue, (void*)vk.queue,
        context.queue_family_index, vk.queue_family);
  }

  retro_hw_render_interface_vulkan& ri = s.vk_interface;
  ri.interface_type = RETRO_HW_RENDER_INTERFACE_VULKAN;
  ri.interface_version = RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION;
  ri.handle = &s;
  ri.instance = vk.instance;
  ri.gpu = vk.gpu;
  ri.device = vk.device;
  ri.get_device_proc_addr = HostGetDeviceProcAddr;
  ri.get_instance_proc_addr = HostGetInstanceProcAddr;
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

  if (s.hw.context_reset)
    s.hw.context_reset();
  return true;
}

// RetroArch's order: context_destroy (video driver frees the HW context), retro_unload_game, then destroy_device
// when the Vulkan context goes, then retro_deinit.
void ContextDestroy()
{
  Session& s = *s_session;
  Vk& vk = s_vk;
  if (!vk.device || !s.vk_interface.device)
    return;
  {
    DeviceGuard lock;
    vk.DeviceWaitIdle(vk.device);
  }
  if (s.hw.context_destroy)
    s.hw.context_destroy();
}

void DestroyHWContext()
{
  Session& s = *s_session;
  Vk& vk = s_vk;
  if (!vk.device)
    return;
  if (s.negotiation && s.negotiation->destroy_device)
  {
    s.destroy_device_calls++;
    s.negotiation->destroy_device();
  }
  if (s.own_device)
  {
    vk.DestroyDevice(vk.device, nullptr);
    vk.device = VK_NULL_HANDLE;
    vk.queue = VK_NULL_HANDLE;
    vk.device_extensions.clear();
  }
}


//////////////////////////////////////////////////////////////////////////
// Readback
//////////////////////////////////////////////////////////////////////////

bool ReadbackLastImage(std::vector<uint8_t>* rgba, unsigned* out_w, unsigned* out_h)
{
  Session& s = *s_session;
  Vk& vk = s_vk;
  if (!s.have_image || s.frame_width == 0)
    return false;

  const unsigned w = s.frame_width;
  const unsigned h = s.frame_height;
  const VkImage image = s.last_image.create_info.image;
  const VkFormat format = s.last_image.create_info.format;
  // The bytes as they are (an sRGB image's bytes are its sRGB values: PSXR diorama's test core).
  if (format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_B8G8R8A8_UNORM && format != VK_FORMAT_R8G8B8A8_SRGB &&
      format != VK_FORMAT_B8G8R8A8_SRGB)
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
  // PSXR next-controls: cached memory first (the CPU reads it back: uncached, a 4K picture's
  // copy held the core's thread some 60 ms), then any the CPU sees.
  for (const VkMemoryPropertyFlags want :
       {VkMemoryPropertyFlags{VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                              VK_MEMORY_PROPERTY_HOST_CACHED_BIT},
        VkMemoryPropertyFlags{VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT}})
  {
    for (uint32_t i = 0; i < mp.memoryTypeCount && type == UINT32_MAX; i++)
    {
      if ((req.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
        type = i;
    }
    if (type != UINT32_MAX)
      break;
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
  barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.oldLayout = s.last_image.image_layout;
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
  barrier.newLayout = s.last_image.image_layout;
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                        nullptr, 1, &barrier);
  vk.EndCommandBuffer(cmd);

  VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
  si.commandBufferCount = 1;
  si.pCommandBuffers = &cmd;
  {
    QueueGuard lock;
    vk.QueueSubmit(vk.queue, 1, &si, VK_NULL_HANDLE);
    vk.QueueWaitIdle(vk.queue);
  }

  void* map;
  vk.MapMemory(vk.device, memory, 0, size, 0, &map);
  rgba->resize(size);
  std::memcpy(rgba->data(), map, size);
  vk.UnmapMemory(vk.device, memory);
  if (format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB)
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

//////////////////////////////////////////////////////////////////////////
// libretro callbacks
//////////////////////////////////////////////////////////////////////////

bool Environment(unsigned cmd, void* data)
{
  Session& s = *s_session;
  // The VR calls (vr_calls.h), shared with pcsx2-qt's native PS2.
  if (bool result = false; VrEnvironment(s.vr, cmd, data, s.frame, s_xr, &s.options_mutex, &result))
    return result;
  switch (cmd)
  {
    // PSXR qt-cores: the discs of a multi-disc game (the .m3u), for pcsx2-qt's Change Disc.
    case RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION:
      *static_cast<unsigned*>(data) = 1;
      return true;
    case RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE:
    {
      const auto* d = static_cast<const retro_disk_control_callback*>(data);
      s.disk = {};
      s.disk.set_eject_state = d->set_eject_state;
      s.disk.get_eject_state = d->get_eject_state;
      s.disk.get_image_index = d->get_image_index;
      s.disk.set_image_index = d->set_image_index;
      s.disk.get_num_images = d->get_num_images;
      s.disk.replace_image_index = d->replace_image_index;
      s.disk.add_image_index = d->add_image_index;
      Log("the core controls its discs");
      return true;
    }
    case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE:
      s.disk = *static_cast<const retro_disk_control_ext_callback*>(data);
      Log("the core controls its discs (ext)");
      return true;

    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      static_cast<retro_log_callback*>(data)->log = CoreLog;
      return true;

    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      *static_cast<const char**>(data) = s_opt.system_dir.c_str();
      return true;

    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
      *static_cast<const char**>(data) = s_opt.save_dir.c_str();
      return true;

    case RETRO_ENVIRONMENT_SET_VARIABLES:
    {
      // "Description; default|other|...": the first value is the default.
      std::lock_guard lock(s.options_mutex);
      s.option_list.clear();
      for (auto* v = static_cast<const retro_variable*>(data); v && v->key; v++)
      {
        const char* semi = v->value ? std::strchr(v->value, ';') : nullptr;
        if (!semi)
          continue;
        std::string values = semi + 1;
        values.erase(0, values.find_first_not_of(' '));
        s.defaults[v->key] = values.substr(0, values.find('|'));
        CoreOption o;
        o.key = v->key;
        o.description.assign(v->value, semi);
        o.default_value = s.defaults[v->key];
        for (size_t pos = 0; pos <= values.size();)
        {
          const size_t bar = values.find('|', pos);
          o.values.push_back(values.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos));
          if (bar == std::string::npos)
            break;
          pos = bar + 1;
        }
        s.option_list.push_back(std::move(o));
      }
      return true;
    }

    case RETRO_ENVIRONMENT_SET_GEOMETRY:
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
    {
      const retro_game_geometry& g = cmd == RETRO_ENVIRONMENT_SET_GEOMETRY ?
                                       *static_cast<const retro_game_geometry*>(data) :
                                       static_cast<const retro_system_av_info*>(data)->geometry;
      const float aspect = g.aspect_ratio > 0.0f ? g.aspect_ratio :
                           g.base_height ? static_cast<float>(g.base_width) / g.base_height : s.aspect;
      if (std::abs(aspect - s.aspect) > 0.001f)
        Log("frame %u: aspect %.3f", s.frame, aspect);
      s.aspect = aspect;
      if (cmd == RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO && s_xr)
        s_xr->SetCoreFps(static_cast<const retro_system_av_info*>(data)->timing.fps);
      if (cmd == RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO && s_audio) // PSXR audio
        s_audio->SetSourceRate(static_cast<const retro_system_av_info*>(data)->timing.sample_rate);
      if (cmd == RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO && s_core &&
          static_cast<const retro_system_av_info*>(data)->timing.sample_rate > 0.0)
        s_core->sample_rate = static_cast<const retro_system_av_info*>(data)->timing.sample_rate; // PSXR qt-cores
      return true;
    }

    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
    case RETRO_ENVIRONMENT_SET_HW_SHARED_CONTEXT:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
      return true;

    case RETRO_ENVIRONMENT_GET_FASTFORWARDING:
      *static_cast<bool*>(data) = s_core && s_core->FastForward();
      return true;

    case RETRO_ENVIRONMENT_GET_THROTTLE_STATE:
    {
      auto* t = static_cast<retro_throttle_state*>(data);
      const bool ff = s_core && s_core->FastForward();
      t->mode = ff ? RETRO_THROTTLE_FAST_FORWARD : RETRO_THROTTLE_NONE;
      // Normal running: the core's own rate. Fast Forward: Fast Forward Speed's (PSXR next-rows).
      t->rate = !s_session ? 0.0f : ff ? s_session->fps * s_core->FastForwardSpeed() / 100.0f : s_session->fps;
      return true;
    }

    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
      *static_cast<bool*>(data) = true;
      return true;

    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
      return true;

    case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
      *static_cast<unsigned*>(data) = RETRO_HW_CONTEXT_VULKAN;
      return true;

    case RETRO_ENVIRONMENT_GET_VARIABLE:
    {
      retro_variable* var = static_cast<retro_variable*>(data);
      std::lock_guard lock(s.options_mutex);
      auto it = s.options.find(var->key);
      if (it == s.options.end())
      {
        it = s.defaults.find(var->key);
        if (it == s.defaults.end())
          return false;
      }
      s.option_storage.push_back(it->second);
      var->value = s.option_storage.back().c_str();
      return true;
    }

    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
    {
      std::lock_guard lock(s.options_mutex);
      *static_cast<bool*>(data) = s.options_changed;
      s.options_changed = false;
      return true;
    }

    case RETRO_ENVIRONMENT_SET_HW_RENDER:
    {
      const retro_hw_render_callback* cb = static_cast<retro_hw_render_callback*>(data);
      if (cb->context_type != RETRO_HW_CONTEXT_VULKAN)
        return false;
      s.hw = *cb;
      s.hw_requested = true;
      return true;
    }

    case RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT:
    {
      auto* iface = static_cast<retro_hw_render_context_negotiation_interface*>(data);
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
      s.negotiation = iface;
      return true;
    }

    case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
      *static_cast<const retro_hw_render_interface**>(data) =
        reinterpret_cast<const retro_hw_render_interface*>(&s.vk_interface);
      return s_vk.device != VK_NULL_HANDLE && s.vk_interface.device != VK_NULL_HANDLE;

    case RETRO_ENVIRONMENT_PSXR_SET_LAYERS:
    {
      // PSXR diorama: the frame's layers for the Diorama (vr/diorama), read on the GPU in queue order.
      if (!s_xr)
        return false; // no headset: don't send them again
      const auto* in = static_cast<const retro_psxr_layers*>(data);
      if (s.layers_calls++ == 0)
        Log("frame %u: PSXR_SET_LAYERS v%u, %u layers", s.frame, in ? in->version : 0, in ? in->count : 0);
      if (!in || in->version != 1 || !in->image || !in->layers || in->count == 0 || !s.frame_width || !s.frame_height)
        return true;
      PSXR::VR::CoreLayers l;
      l.image = in->image->create_info.image;
      l.format = in->image->create_info.format;
      l.layout = in->image->image_layout;
      l.base_layer = in->image->create_info.subresourceRange.baseArrayLayer;
      l.width = s.frame_width; // the shown frame's size (the image may be bigger: its top left)
      l.height = s.frame_height;
      l.count = std::min<unsigned>(in->count, PSXR::VR::CoreLayers::kMaxLayers);
      for (unsigned i = 0; i < l.count; i++)
      {
        const retro_psxr_layer& src = in->layers[i];
        l.layers[i].id = src.id;
        l.layers[i].depth_norm = src.depth_norm;
        l.layers[i].backdrop = (src.flags & RETRO_PSXR_LAYER_BACKDROP) != 0;
        l.layers[i].hud = (src.flags & RETRO_PSXR_LAYER_HUD) != 0;
        l.layers[i].sprite = (src.flags & RETRO_PSXR_LAYER_SPRITE) != 0;
      }
      l.serial = in->serial;
      l.aspect = s.aspect;
      if (s_xr->SubmitLayers(l))
        s.layers_shown++;
      return true;
    }

    default:
      return false;
  }
}

// --xr: the frame the core just presented, as the VR module's CoreFrame. A core that reports two views of one
// screen (SET_VIDEO_VIEWS: PPSSPP's halves, the stereo PS1/PS2 builds) is shown in stereo; else mono.
void PresentToHeadset(unsigned width, unsigned height)
{
  Session& s = *s_session;
  if (!s.have_image)
    return;
  PSXR::VR::CoreFrame f;
  const retro_vulkan_image& img = s.last_image;
  f.color.image = img.create_info.image;
  f.color.view = img.image_view;
  f.color.format = img.create_info.format;
  f.color.layout = img.image_layout;
  f.color.layer = img.create_info.subresourceRange.baseArrayLayer;
  f.color.width = width; // libretro's frame is the top-left width x height of the image
  f.color.height = height;
  f.aspect = s.aspect;
  f.picture = ++s_pictures;
  BuildVrFrame(s.vr, width, height, s.aspect, s_xr, &f);
  // PSXR shaders: console pixels per picture pixel (the Shader pass's grid; libretro's base size
  // carries the upscale).
  if (s_core)
    f.color.scale = f.right.scale = PSXR::VR::Post::NativeScale(s_core->Console(), f.eye_rect[0].width, f.eye_rect[0].height);
  // PSXR qt-cores: no headset, the host shows it (pcsx2-qt's Flat: RunHooks::presented).
  if (!s_xr)
  {
    f.wait_semaphores = s.image_semaphores.empty() ? nullptr : s.image_semaphores.data();
    f.wait_semaphore_count = static_cast<uint32_t>(s.image_semaphores.size());
    s_core->Presented(f);
    s.image_semaphores.clear(); // waited once
    return;
  }
  // Fast Forward: the core runs on while the headset shows what it can; a frame the headset isn't
  // ready for is skipped, not waited for.
  if (s_core && s_core->FastForward() && s_xr->FrameInFlight())
    return;
  f.wait_semaphores = s.image_semaphores.empty() ? nullptr : s.image_semaphores.data();
  f.wait_semaphore_count = static_cast<uint32_t>(s.image_semaphores.size());
  if (!s_xr->WantsFrames())
  {
    if (!s.image_semaphores.empty() && s.semaphores_dropped++ == 0)
      Log("a frame with set_image semaphores went to no headset: they stay signalled");
    return;
  }
  s_xr->SubmitFrame(f);
  s.image_semaphores.clear(); // waited once
}

void VideoRefresh(const void* data, unsigned width, unsigned height, size_t pitch)
{
  Session& s = *s_session;
  if (data == RETRO_HW_FRAME_BUFFER_VALID)
  {
    s.frame_width = width;
    s.frame_height = height;
    s.frames_presented++;
    if (s_xr || (s_core && s_core->HasPresented()))
      PresentToHeadset(width, height);
    s.vr.have_depth = false; // the depth is this frame's only
  }
  else
  {
    s.frames_duped++;
  }
}

void AudioSample(int16_t left, int16_t right)
{
  s_session->audio_frames++;
  const int16_t frame[2] = {left, right};
  if (s_audio)
    s_audio->Push(frame, 1); // PSXR audio
  if (s_core)
    s_core->Audio(frame, 1);
}

size_t AudioSampleBatch(const int16_t* data, size_t frames)
{
  s_session->audio_frames += frames;
  if (s_audio && data)
    s_audio->Push(data, frames);
  if (s_core)
    s_core->Audio(data, frames);
  return frames;
}

void InputPoll()
{
}

// The pads as the host or the input layer left them (LibretroCore::SetPad).
int16_t InputState(unsigned port, unsigned device, unsigned index, unsigned id)
{
  if (port >= kMaxPorts)
    return 0;
  const PadState pad = s_core->Pad(port);
  switch (device & RETRO_DEVICE_MASK)
  {
    case RETRO_DEVICE_JOYPAD:
    {
      unsigned mask = pad.buttons;
      if (port == 0 && s_core->AnalogFrames() > 0)
        mask |= 1u << PSXR_DEVICE_ID_JOYPAD_ANALOG;
      if (id == RETRO_DEVICE_ID_JOYPAD_MASK)
        return static_cast<int16_t>(mask & 0xffffu);
      return (id < 32 && (mask & (1u << id))) ? 1 : 0;
    }
    case RETRO_DEVICE_ANALOG:
      return (index < 2 && id < 2) ? pad.analog[index][id] : 0;
    default:
      return 0;
  }
}

//////////////////////////////////////////////////////////////////////////
// Signals, threads, mappings
//////////////////////////////////////////////////////////////////////////

const int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGSYS, SIGFPE, SIGABRT, SIGTRAP};

struct SignalSnapshot
{
  struct sigaction sa[sizeof(kSignals) / sizeof(kSignals[0])];
  void Take()
  {
    for (size_t i = 0; i < std::size(kSignals); i++)
      sigaction(kSignals[i], nullptr, &sa[i]);
  }
  void Restore() const
  {
    for (size_t i = 0; i < std::size(kSignals); i++)
      sigaction(kSignals[i], &sa[i], nullptr);
  }
};

void* HandlerAddress(const struct sigaction& sa)
{
  return (sa.sa_flags & SA_SIGINFO) ? reinterpret_cast<void*>(sa.sa_sigaction) : reinterpret_cast<void*>(sa.sa_handler);
}

std::string DescribeHandler(const struct sigaction& sa)
{
  void* addr = HandlerAddress(sa);
  if (addr == reinterpret_cast<void*>(SIG_DFL))
    return "SIG_DFL";
  if (addr == reinterpret_cast<void*>(SIG_IGN))
    return "SIG_IGN";
  Dl_info info = {};
  char buf[512];
  if (dladdr(addr, &info) && info.dli_fname)
  {
    const char* base = std::strrchr(info.dli_fname, '/');
    std::snprintf(buf, sizeof(buf), "%s:%s", base ? base + 1 : info.dli_fname,
                  info.dli_sname ? info.dli_sname : "?");
  }
  else
  {
    std::snprintf(buf, sizeof(buf), "%p (not in any loaded object)", addr);
  }
  return buf;
}

void DiffSignals(const char* when, const SignalSnapshot& before, const SignalSnapshot& after)
{
  for (size_t i = 0; i < std::size(kSignals); i++)
  {
    if (HandlerAddress(before.sa[i]) != HandlerAddress(after.sa[i]))
      Log("%s: %s %s -> %s", when, strsignal(kSignals[i]), DescribeHandler(before.sa[i]).c_str(),
          DescribeHandler(after.sa[i]).c_str());
  }
}

std::vector<std::string> ThreadNames()
{
  std::vector<std::string> names;
  if (DIR* d = opendir("/proc/self/task"))
  {
    while (dirent* e = readdir(d))
    {
      if (e->d_name[0] == '.')
        continue;
      std::ifstream f(std::string("/proc/self/task/") + e->d_name + "/comm");
      std::string name;
      std::getline(f, name);
      names.push_back(name);
    }
    closedir(d);
  }
  return names;
}

bool Mapped(const std::string& path)
{
  char real[PATH_MAX];
  const std::string want = realpath(path.c_str(), real) ? real : path;
  std::ifstream maps("/proc/self/maps");
  std::string line;
  while (std::getline(maps, line))
  {
    if (line.find(want) != std::string::npos)
      return true;
  }
  return false;
}


//////////////////////////////////////////////////////////////////////////
// Running one core
//////////////////////////////////////////////////////////////////////////

std::map<std::string, void*> s_kept_handles;

bool LoadCore(Core& c, const std::string& path)
{
  c.handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!c.handle)
  {
    Log("dlopen(%s) failed: %s", path.c_str(), dlerror());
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
  LOAD(retro_reset);
#undef LOAD
  // Optional: cheats and system RAM.
  c.retro_cheat_reset = reinterpret_cast<decltype(c.retro_cheat_reset)>(dlsym(c.handle, "retro_cheat_reset"));
  c.retro_cheat_set = reinterpret_cast<decltype(c.retro_cheat_set)>(dlsym(c.handle, "retro_cheat_set"));
  c.retro_get_memory_data = reinterpret_cast<decltype(c.retro_get_memory_data)>(dlsym(c.handle, "retro_get_memory_data"));
  c.retro_get_memory_size = reinterpret_cast<decltype(c.retro_get_memory_size)>(dlsym(c.handle, "retro_get_memory_size"));
  return ok;
}


bool SaveState(const std::string& path, size_t* out_size)
{
  Core& c = s_session->core;
  const size_t size = c.retro_serialize_size();
  // PSXR next-memory: Azahar's savemem (alt_core_host.cpp): the state's buffer is left out of the
  // memory watch's rules while it is held (frame_xr/mem_watch.h)
  const Common::TransientMemory::Hold hold(size);
  std::vector<uint8_t> state(size);
  if (!size || !c.retro_serialize(state.data(), size))
    return false;
  VR::Achievements::AppendProgress(&state); // PSXR achievements: behind the core's bytes
  std::ofstream f(path, std::ios::binary);
  f.write(reinterpret_cast<const char*>(state.data()), static_cast<std::streamsize>(state.size()));
  Log("saved state %s (%zu bytes) at frame %u", path.c_str(), size, s_session->frame);
  if (out_size)
    *out_size = size;
  return f.good();
}

bool LoadState(const std::string& path, bool log = true, bool same_game = false)
{
  if (!same_game && VR::Achievements::HardcoreActive()) // PSXR achievements
  {
    Log("load state %s: refused, Hardcore Mode is on", path.c_str());
    return false;
  }
  // One read (a byte at a time took ~200 ms for a 71 MB PS2 state, each retry, while the core's VM waited).
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  std::vector<uint8_t> state;
  if (f)
  {
    state.resize(static_cast<size_t>(f.tellg()));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(state.data()), static_cast<std::streamsize>(state.size())))
      state.clear();
  }
  const std::vector<uint8_t> progress = VR::Achievements::TakeProgress(&state);
  const bool ok = !state.empty() && s_session->core.retro_unserialize(state.data(), state.size());
  if (ok)
    VR::Achievements::LoadProgress(progress);
  if (ok && s_audio)
    s_audio->Reset(); // PSXR audio: the sound before the load is not the game's any more
  if (log)
    Log("load state %s: %s", path.c_str(), ok ? "ok" : "FAILED");
  return ok;
}

const char* CommandName(VR::CoreCommand command)
{
  switch (command)
  {
    case VR::CoreCommand::Pause:
      return "pause";
    case VR::CoreCommand::Resume:
      return "resume";
    case VR::CoreCommand::Reset:
      return "reset";
    case VR::CoreCommand::SaveState:
      return "save state";
    case VR::CoreCommand::LoadState:
      return "load state";
    case VR::CoreCommand::Unload:
      return "unload";
    case VR::CoreCommand::Screenshot:
      return "screenshot";
    case VR::CoreCommand::Analog:
      return "analog";
    case VR::CoreCommand::ChangeDisc:
      return "change disc";
    case VR::CoreCommand::FrameAdvance:
      return "frame advance";
    case VR::CoreCommand::Thumbnail:
      return "thumbnail";
  }
  return "?";
}

// The console a core runs, from its library name.
const char* ConsoleOf(const char* library_name)
{
  const std::string name = library_name ? library_name : "";
  if (name.find("PPSSPP") != std::string::npos)
    return "PSP";
  if (name.find("SX2") != std::string::npos)
    return "PS2"; // ARMSX2, PCSX2, LRPS2
  if (name.find("PS1") != std::string::npos || name.find("DuckStation") != std::string::npos)
    return "PS1";
  return "";
}

//////////////////////////////////////////////////////////////////////////
// LibretroCore: the core's thread and CoreControl
//////////////////////////////////////////////////////////////////////////

LibretroCore::LibretroCore(RunOptions options_, RunHooks hooks_)
  : options(std::move(options_)), hooks(std::move(hooks_)), session(std::make_unique<Session>())
{
}

LibretroCore::~LibretroCore()
{
  if (thread.joinable())
    thread.join();
}

void LibretroCore::Start()
{
  {
    std::lock_guard lock(queue_mutex);
    accepting = true;
  }
  thread = std::thread([this] { ThreadMain(); });
}

std::string LibretroCore::EndMessage() const
{
  std::lock_guard lock(end_mutex);
  return end_message;
}

bool LibretroCore::Join()
{
  if (thread.joinable())
    thread.join();
  return result;
}

void LibretroCore::ThreadMain()
{
  result = Run();
  std::vector<Done> unloaded;
  {
    std::lock_guard lock(queue_mutex);
    accepting = false;
    unloaded.swap(unload_done);
  }
  running = false;
  paused = false;
  for (Done& done : unloaded)
  {
    if (done)
      done({VR::CoreCommand::Unload, true, "unloaded"});
  }
  FailQueued();
  ended = true;
}

void LibretroCore::FailQueued()
{
  std::deque<Command> left;
  {
    std::lock_guard lock(queue_mutex);
    left.swap(queue);
  }
  for (Command& c : left)
  {
    // The core is gone either way: an Unload got what it asked for.
    const bool unload = c.command == VR::CoreCommand::Unload;
    if (c.done)
      c.done({c.command, unload, unload ? "unloaded" : "the core stopped"});
  }
}

void LibretroCore::Request(VR::CoreCommand command, const std::string& path, Done done)
{
  {
    std::lock_guard lock(queue_mutex);
    if (accepting)
    {
      queue.push_back({command, path, std::move(done)});
      queue_cv.notify_all();
      return;
    }
  }
  if (done)
    done({command, false, "no core runs"});
}

bool LibretroCore::RunCommands()
{
  Session& s = *session;
  for (;;)
  {
    Command c;
    {
      std::lock_guard lock(queue_mutex);
      if (queue.empty())
        return false;
      c = std::move(queue.front());
      queue.pop_front();
    }
    VR::CoreCommandResult r;
    r.command = c.command;
    switch (c.command)
    {
      case VR::CoreCommand::Pause:
        r.ok = true;
        r.detail = paused ? "already paused" : "";
        paused = true;
        if (s_audio)
          s_audio->SetPaused(true); // PSXR audio
        break;
      case VR::CoreCommand::Resume:
        r.ok = true;
        r.detail = paused ? "" : "not paused";
        if (paused)
          resumed = true;
        paused = false;
        if (s_audio)
          s_audio->SetPaused(false);
        break;
      case VR::CoreCommand::FrameAdvance:
      {
        if (VR::Achievements::HardcoreActive()) // PSXR achievements
        {
          r.ok = false;
          r.detail = VR::Achievements::Words::kRefused;
          break;
        }
        // PSXR qt-cores: one retro_run, here between two (the loop runs none while paused).
        if (!paused)
          paused = true;
        const uint64_t before = frames;
        RunFrames(1);
        if (hooks.after_frame)
          hooks.after_frame(*this);
        r.ok = frames == before + 1;
        r.detail = "frame " + std::to_string(static_cast<unsigned long long>(frames.load()));
        break;
      }
      case VR::CoreCommand::Reset:
        Reset();
        r.ok = true;
        break;
      case VR::CoreCommand::SaveState:
      {
        size_t size = 0;
        r.ok = !c.path.empty() && SaveState(c.path, &size);
        r.detail = r.ok ? c.path + ", " + std::to_string(size) + " bytes" : c.path;
        break;
      }
      case VR::CoreCommand::LoadState:
        r.ok = !c.path.empty() && LoadState(c.path);
        r.detail = c.path;
        break;
      case VR::CoreCommand::Screenshot:
      {
        std::vector<uint8_t> rgba;
        unsigned w = 0, h = 0;
        r.ok = !c.path.empty() && ReadLastImage(&rgba, &w, &h) && VR::Png::Write(c.path, rgba, w, h);
        r.detail = r.ok ? c.path + ", " + std::to_string(w) + "x" + std::to_string(h) : c.path;
        break;
      }
      case VR::CoreCommand::Thumbnail:
      {
        // PSXR next-controls: an autosave's picture: the left eye (3D draws both side by side),
        // made card-sized here, so the PNG is a few KB (a whole one held the game 0.1 to 0.2 s).
        std::vector<uint8_t> rgba;
        unsigned w = 0, h = 0;
        const auto t0 = std::chrono::steady_clock::now();
        r.ok = !c.path.empty() && ReadLastImage(&rgba, &w, &h);
        const auto t1 = std::chrono::steady_clock::now();
        if (r.ok)
        {
          unsigned x0 = 0, y0 = 0, ew = w, eh = h;
          for (const retro_video_view& v : s.vr.views)
            if (v.screen == 0 && v.eye == RETRO_VIDEO_VIEW_EYE_LEFT && v.width && v.height && v.x + v.width <= w &&
                v.y + v.height <= h)
            {
              x0 = v.x, y0 = v.y, ew = v.width, eh = v.height;
              break;
            }
          std::vector<uint8_t> eye(static_cast<size_t>(ew) * eh * 4);
          for (unsigned y = 0; y < eh; y++)
            std::memcpy(eye.data() + static_cast<size_t>(y) * ew * 4,
                        rgba.data() + (static_cast<size_t>(y0 + y) * w + x0) * 4, static_cast<size_t>(ew) * 4);
          // The eye's shape as the screen shows it (the core's aspect is the whole picture's).
          const float aspect = s.aspect > 0.0f ? s.aspect * (static_cast<float>(ew) / w) * (static_cast<float>(h) / eh) : 0.0f;
          const std::vector<uint8_t> small = VR::Autosave::Fit(eye, static_cast<int>(ew), static_cast<int>(eh),
                                                               VR::Autosave::kThumbW, VR::Autosave::kThumbH, aspect);
          r.ok = !small.empty() && VR::Png::Write(c.path, small, VR::Autosave::kThumbW, VR::Autosave::kThumbH);
        }
        const auto ms = [](auto d) {
          return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(d).count());
        };
        r.detail = r.ok ? c.path + ", from " + std::to_string(w) + "x" + std::to_string(h) + " (read " +
                            ms(t1 - t0) + " ms, all " + ms(std::chrono::steady_clock::now() - t0) + " ms)" :
                          c.path;
        break;
      }
      case VR::CoreCommand::ChangeDisc:
      {
        // PSXR qt-cores: the tray opens, the disc changes, the tray shuts (RetroArch's order).
        Session& ds = *session;
        const unsigned index = static_cast<unsigned>(std::strtoul(c.path.c_str(), nullptr, 10));
        r.ok = ds.disk.set_eject_state && ds.disk.set_image_index && ds.disk.get_num_images &&
               index < ds.disk.get_num_images() && ds.disk.set_eject_state(true) &&
               ds.disk.set_image_index(index) && ds.disk.set_eject_state(false);
        r.detail = "disc " + std::to_string(index + 1);
        if (ds.disk.get_image_label)
        {
          char label[256] = {};
          if (ds.disk.get_image_label(index, label, sizeof(label)) && label[0])
            r.detail += std::string(" (") + label + ")";
        }
        break;
      }
      case VR::CoreCommand::Analog:
        // Held for a few frames, as a press: a game reads its pad once a frame at most.
        analog_frames = kAnalogPressFrames;
        r.ok = true;
        r.detail = "held " + std::to_string(kAnalogPressFrames) + " frames as input id " +
                   std::to_string(PSXR_DEVICE_ID_JOYPAD_ANALOG);
        break;
      case VR::CoreCommand::Unload:
      {
        // Done comes after the teardown (ThreadMain).
        Log("control: unload at frame %u", s.frame);
        std::lock_guard lock(queue_mutex);
        unload_done.push_back(std::move(c.done));
        return true;
      }
    }
    Log("control: %s at frame %u: %s%s%s", CommandName(c.command), s.frame, r.ok ? "ok" : "FAILED",
        r.detail.empty() ? "" : ", ", r.detail.c_str());
    if (c.done)
      c.done(r);
  }
}

bool LibretroCore::Running() const
{
  return running;
}

bool LibretroCore::Paused() const
{
  return paused;
}

const char* LibretroCore::Console() const
{
  return console;
}

uint64_t LibretroCore::Frames() const
{
  return frames;
}

void LibretroCore::SetFastForward(bool on)
{
  if (fast_forward.exchange(on) == on)
    return;
  if (s_audio)
    s_audio->SetFastForward(on); // PSXR audio
  const auto now = std::chrono::steady_clock::now();
  if (on)
  {
    ff_since = now;
    ff_frames = frames;
    ff_pictures = s_pictures;
    Log("control: fast forward on at frame %llu, %d%%", static_cast<unsigned long long>(frames.load()),
        ff_speed.load());
    return;
  }
  const double s = std::chrono::duration<double>(now - ff_since).count();
  const uint64_t n = frames - ff_frames;
  const uint64_t p = s_pictures - ff_pictures;
  Log("control: fast forward off: %llu frames, %llu pictures in %.2f s (%.1f pictures a second)",
      static_cast<unsigned long long>(n), static_cast<unsigned long long>(p), s, s > 0.0 ? p / s : 0.0);
  resumed = true; // the pacing starts again from now, no catching up
}

bool LibretroCore::FastForward() const
{
  return fast_forward;
}

void LibretroCore::SetFastForwardSpeed(int percent)
{
  ff_speed = std::clamp(percent, 100, 1000);
}

void LibretroCore::SetPad(unsigned port, const PadState& state)
{
  if (port >= kMaxPorts)
    return;
  std::lock_guard lock(pads_mutex);
  pads[port] = state;
}

PadState LibretroCore::Pad(unsigned port) const
{
  if (port >= kMaxPorts)
    return {};
  std::lock_guard lock(pads_mutex);
  return pads[port];
}

std::vector<CoreOption> LibretroCore::Options() const
{
  std::lock_guard lock(session->options_mutex);
  return session->option_list;
}

bool LibretroCore::SetOption(const std::string& key, const std::string& value)
{
  Session& s = *session;
  std::lock_guard lock(s.options_mutex);
  if (!s.defaults.count(key))
    return false;
  s.options[key] = value;
  s.options_changed = true;
  return true;
}

std::string LibretroCore::OptionValue(const std::string& key) const
{
  Session& s = *session;
  std::lock_guard lock(s.options_mutex);
  if (auto it = s.vr.readback.find(key); it != s.vr.readback.end())
    return it->second;
  if (auto it = s.options.find(key); it != s.options.end())
    return it->second;
  if (auto it = s.defaults.find(key); it != s.defaults.end())
    return it->second;
  return {};
}

std::string LibretroCore::ReadBack(const std::string& key) const
{
  Session& s = *session;
  std::lock_guard lock(s.options_mutex);
  auto it = s.vr.readback.find(key);
  return it == s.vr.readback.end() ? std::string() : it->second;
}

void LibretroCore::RunFrames(unsigned n)
{
  Session& s = *session;
  for (unsigned i = 0; i < n; i++)
  {
    if (hooks.before_frame)
      hooks.before_frame(*this, s.frame);
    const unsigned presented_before = s.frames_presented;
    s.core.retro_run();
    game_meter.Frame(s.frames_presented != presented_before, s.fps); // PSXR next-rows: Stats
    VR::DynamicRes::NoteGameFrame(s.frames_presented != presented_before); // and Dynamic Resolution
    s.frame++;
    frames = s.frame;
    if (analog_frames > 0)
      analog_frames--;
  }
}

bool LibretroCore::SaveState(const std::string& path, size_t* size)
{
  return Libretro::SaveState(path, size);
}

bool LibretroCore::LoadState(const std::string& path)
{
  return Libretro::LoadState(path);
}

bool LibretroCore::Serialize(std::vector<uint8_t>* state)
{
  Core& c = session->core;
  state->resize(c.retro_serialize_size());
  return !state->empty() && c.retro_serialize(state->data(), state->size());
}

bool LibretroCore::Unserialize(const std::vector<uint8_t>& state)
{
  return session->core.retro_unserialize(state.data(), state.size());
}

void LibretroCore::Reset()
{
  session->core.retro_reset();
  resets++;
  VR::Achievements::GameReset(); // PSXR achievements: Hardcore Mode starts here
}

bool LibretroCore::ResetCheats()
{
  if (!session->core.retro_cheat_reset)
    return false;
  session->core.retro_cheat_reset();
  return true;
}

bool LibretroCore::SetCheat(unsigned index, bool enabled, const std::string& code)
{
  if (!session->core.retro_cheat_set)
    return false;
  session->core.retro_cheat_set(index, enabled, code.c_str());
  return true;
}

uint8_t* LibretroCore::Memory(unsigned id, size_t* size)
{
  const Core& c = session->core;
  uint8_t* ram = c.retro_get_memory_data ? static_cast<uint8_t*>(c.retro_get_memory_data(id)) : nullptr;
  *size = ram && c.retro_get_memory_size ? c.retro_get_memory_size(id) : 0;
  return *size ? ram : nullptr;
}

bool LibretroCore::ReadLastImage(std::vector<uint8_t>* rgba, unsigned* w, unsigned* h)
{
  return ReadbackLastImage(rgba, w, h);
}

unsigned LibretroCore::FramesPresented() const
{
  return session->frames_presented;
}

unsigned LibretroCore::ViewsStatus() const
{
  return session->vr.vr_status;
}

void LibretroCore::SetViewsStatus(unsigned status)
{
  session->vr.vr_status = status;
}

void LibretroCore::SetPose(const Pose& pose)
{
  session->vr.pose = pose;
}

const std::vector<retro_video_view>& LibretroCore::Views() const
{
  return session->vr.views;
}

unsigned LibretroCore::ViewsFlags() const
{
  return session->vr.views_flags;
}

VRCalls LibretroCore::Calls() const
{
  const Session& s = *session;
  return {s.vr.vr_status_calls, s.vr.views_calls, s.vr.vr_frame_state_calls, s.vr.vr_head_pose_calls};
}

// The run, on the core's thread: from dlopen to dlclose.
bool LibretroCore::Run()
{
  Session& session = *this->session;
  const RunOptions& spec = options;
  session.options = spec.options;
  session.vr.vr_status = spec.vr_status;
  s_session = &session;
  s_core = this;
  const char* slash = std::strrchr(spec.core.c_str(), '/');
  s_tag = slash ? slash + 1 : spec.core;
  if (s_tag.size() > 3 && s_tag.compare(s_tag.size() - 3, 3, ".so") == 0)
    s_tag.resize(s_tag.size() - 3);

  Log("=== %s: %s, %u frames ===", spec.core.c_str(), spec.game.c_str(), spec.frames);
  SignalSnapshot sig_before;
  sig_before.Take();
  const size_t threads_before = ThreadNames().size();
  const bool was_mapped = Mapped(spec.core);
  Log("before load: %zu threads, core %s mapped", threads_before, was_mapped ? "already" : "not");

  // Frames are wanted again (a core before this one stopped), from this core's first picture.
  if (s_xr)
    s_xr->CoreStarting();

  Core& c = session.core;
  if (!LoadCore(c, spec.core))
    return false;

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
  console = ConsoleOf(sysinfo.library_name);

  retro_game_info game = {};
  game.path = spec.game.c_str();
  bool ok = c.retro_load_game(&game);
  if (!ok)
  {
    Log("retro_load_game failed%s%s", session.vr.last_message.empty() ? "" : ": ", session.vr.last_message.c_str());
    load_failed = true;
  }
  if (ok && (!session.hw_requested || !SetupHWContext()))
  {
    Log("HW context setup failed");
    ok = false;
  }

  bool image_ok = false;
  if (ok)
  {
    running = true;
    retro_system_av_info av = {};
    c.retro_get_system_av_info(&av);
    if (av.timing.sample_rate > 0.0)
      sample_rate = av.timing.sample_rate; // PSXR qt-cores: RunHooks::audio
    Log("av: %ux%u (max %ux%u) aspect %.3f, %.3f fps, %.0f Hz", av.geometry.base_width, av.geometry.base_height,
        av.geometry.max_width, av.geometry.max_height, av.geometry.aspect_ratio, av.timing.fps, av.timing.sample_rate);
    session.aspect = av.geometry.aspect_ratio > 0.0f ? av.geometry.aspect_ratio :
                     av.geometry.base_height        ? static_cast<float>(av.geometry.base_width) / av.geometry.base_height :
                                                      4.0f / 3.0f;
    session.fps = static_cast<float>(av.timing.fps);
    if (s_xr)
      s_xr->SetCoreFps(av.timing.fps);
    if (s_audio) // PSXR audio: this game's rate, from an empty queue
    {
      s_audio->SetSourceRate(av.timing.sample_rate);
      s_audio->Reset();
      s_audio->SetPaused(false);
      s_audio->SetFastForward(fast_forward);
    }

    bool state_ok = true;
    if (!spec.load_state.empty() && !spec.same_game && VR::Achievements::HardcoreActive())
      Log("load state %s: not loaded, Hardcore Mode is on", spec.load_state.c_str()); // PSXR achievements
    else if (!spec.load_state.empty())
    {
      // Let the core settle before unserialize: ARMSX2 boots its VM on its own thread and refuses a state
      // until the VM is up, so a slow disc start fails a load after a fixed 2 frames. A retry each frame
      // (paced, its dupes come back at once) for up to 30 s: ARMSX2 refuses loads until its fast boot is out of
      // the BIOS (about 95 frames), which took more than 10 s on a loaded desktop (integ, 2026-12-09).
      RunFrames(2);
      int tries = 1;
      state_ok = Libretro::LoadState(spec.load_state, false, spec.same_game);
      const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(30);
      std::error_code ec;
      for (; !state_ok && std::filesystem::exists(spec.load_state, ec) && std::chrono::steady_clock::now() < give_up; tries++)
      {
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        RunFrames(1);
        state_ok = Libretro::LoadState(spec.load_state, false, spec.same_game);
      }
      Log("load state %s: %s (frame %u, %d tries)", spec.load_state.c_str(), state_ok ? "ok" : "FAILED", session.frame,
          tries);
    }

    const double pace_fps = spec.pace_fps > 1.0 ? spec.pace_fps : av.timing.fps; // PSXR frame gen, tests
    const auto frame_time = std::chrono::duration<double>(1.0 / (pace_fps > 1.0 ? pace_fps : 60.0));
    auto next = std::chrono::steady_clock::now();
    const auto run_start = next;
    // PSXR audio: the windows of the speed log start here too (after a state load's tries).
    VR::Audio::Stats audio_window = s_audio ? s_audio->GetStats() : VR::Audio::Stats{};
    size_t audio_window_frames = session.audio_frames;
    const unsigned presented_start = session.frames_presented;
    auto window_start = run_start;
    unsigned window_presented = presented_start;
    const auto elapsed = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - run_start).count(); };
    bool last_dupe = false;
    for (unsigned i = 0; i < spec.frames && (spec.seconds <= 0.0 || elapsed() < spec.seconds);)
    {
      // CoreControl's requests, between two retro_runs.
      if (RunCommands())
        break;
      if (session.vr.shutdown_asked)
      {
        Log("the core asked to shut down: the run stops");
        shutdown_asked = true;
        break;
      }
      if (s_xr && s_xr->Ended())
      {
        Log("the XR session ended: the run stops");
        break;
      }
      if (paused)
      {
        // No retro_run: the headset keeps showing the last picture. Requests still run (load, unload, resume).
        game_meter.Pause();
        std::unique_lock lock(queue_mutex);
        queue_cv.wait_for(lock, std::chrono::milliseconds(20), [&] { return !queue.empty(); });
        continue;
      }
      if (resumed.exchange(false))
        next = std::chrono::steady_clock::now(); // no catching up on the paused time
      // Fast Forward paces at Fast Forward Speed (PSXR next-rows: Azahar's 150 to 400%). A core that paces
      // itself (ARMSX2) answers an early retro_run with a dupe: that one is paced too.
      if (spec.pace)
      {
        if (fast_forward)
          next = std::max(next, std::chrono::steady_clock::now() -
                                    std::chrono::duration_cast<std::chrono::steady_clock::duration>(frame_time));
        const double speed = fast_forward && !last_dupe ? ff_speed.load() / 100.0 : 1.0;
        next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(frame_time / speed);
        std::this_thread::sleep_until(next);
      }
      const unsigned presented_before = session.frames_presented;
      RunFrames(1);
      last_dupe = session.frames_presented == presented_before;
      if (spec.idle_us && session.frames_presented == presented_before)
        std::this_thread::sleep_for(std::chrono::microseconds(spec.idle_us));
      if (spec.seconds > 0.0)
      {
        const auto now = std::chrono::steady_clock::now();
        const double w = std::chrono::duration<double>(now - window_start).count();
        if (w >= 10.0)
        {
          Log("speed: t=%.0fs presented %.2f/s over the last %.1fs", elapsed(),
              (session.frames_presented - window_presented) / w, w);
          // PSXR audio: the core's samples a second against its rate, what the device took, underruns.
          const double core_sps = (session.audio_frames - audio_window_frames) / w;
          if (s_audio)
          {
            const VR::Audio::Stats a = s_audio->GetStats();
            Log("audio: t=%.0fs core %.0f samples/s (%.1f%% of %.0f Hz), peak %.3f, device %.0f/s at %u Hz, "
                "queued %.1f ms, underruns %llu (+%llu), dropped +%llu",
                elapsed(), core_sps, 100.0 * core_sps / av.timing.sample_rate, av.timing.sample_rate, a.peak_in,
                (a.frames_out - audio_window.frames_out) / w, a.device_rate, a.queued_ms,
                static_cast<unsigned long long>(a.underruns),
                static_cast<unsigned long long>(a.underruns - audio_window.underruns),
                static_cast<unsigned long long>(a.frames_dropped - audio_window.frames_dropped));
            audio_window = a;
          }
          else
            Log("audio: t=%.0fs core %.0f samples/s (%.1f%% of %.0f Hz), no output", elapsed(), core_sps,
                100.0 * core_sps / av.timing.sample_rate, av.timing.sample_rate);
          audio_window_frames = session.audio_frames;
          window_start = now;
          window_presented = session.frames_presented;
        }
      }
      if (session.disk.get_num_images) // PSXR qt-cores: Change Disc's menu
      {
        const unsigned count = session.disk.get_num_images();
        if (count != disk_count.load() || (i == 0 && count > 0))
        {
          // The labels once per count (an .m3u's "file|label" lines, or the core's own names).
          std::vector<std::string> labels(count);
          for (unsigned d = 0; d < count && session.disk.get_image_label; d++)
          {
            char label[256] = {};
            if (session.disk.get_image_label(d, label, sizeof(label)))
              labels[d] = label;
          }
          SetDiskLabels(labels);
          std::string list;
          for (unsigned d = 0; d < count; d++)
            list += (d ? ", " : "") + (labels[d].empty() ? "disc " + std::to_string(d + 1) : labels[d]);
          Log("discs: %u (%s)", count, list.c_str());
        }
        disk_count = count;
        disk_index = session.disk.get_image_index ? session.disk.get_image_index() : 0;
      }
      if (hooks.after_frame)
        hooks.after_frame(*this);
      if (i == 0)
      {
        SignalSnapshot now;
        now.Take();
        DiffSignals("after load + first frame", sig_before, now);
      }
      i++;
    }

    if (s_audio) // PSXR audio: nothing of this game plays on
    {
      const VR::Audio::Stats a = s_audio->GetStats();
      Log("audio: in %llu frames, out %llu at %u Hz, dropped %llu, underruns %llu",
          static_cast<unsigned long long>(a.frames_in), static_cast<unsigned long long>(a.frames_out), a.device_rate,
          static_cast<unsigned long long>(a.frames_dropped), static_cast<unsigned long long>(a.underruns));
      s_audio->Reset();
    }
    // The screen lets go of the core's images.
    if (s_xr)
      s_xr->CoreStopped();
    if (hooks.stopped)
      hooks.stopped(*this);
    Log("frames run %u, presented %u, duped %u, audio frames %zu", session.frame, session.frames_presented,
        session.frames_duped, session.audio_frames);
    {
      const double wall = elapsed();
      const unsigned presented = session.frames_presented - presented_start;
      Log("SPEED SUMMARY: %u host frames, %u presented in %.2fs wall = %.2f presented/s (%.1f%% of %.3f), "
          "audio %.0f samples/s (%.1f%% of %.0f Hz)",
          session.frame, presented, wall, wall > 0 ? presented / wall : 0.0,
          wall > 0 ? 100.0 * presented / wall / av.timing.fps : 0.0, av.timing.fps,
          wall > 0 ? session.audio_frames / wall : 0.0, wall > 0 ? 100.0 * session.audio_frames / wall / av.timing.sample_rate : 0.0,
          av.timing.sample_rate);
    }
    {
      SignalSnapshot now;
      now.Take();
      DiffSignals("after the run", sig_before, now);
    }
    Log("threads now %zu (was %zu)", ThreadNames().size(), threads_before);

    image_ok = (hooks.finished ? hooks.finished(*this) : true) && state_ok;
    running = false;
    game_meter.Clear();
  }

  ContextDestroy();
  c.retro_unload_game();
  DestroyHWContext();
  c.retro_deinit();
  if (session.vr.vr_status_calls || session.vr.views_calls)
    Log("VR calls: status %u, set_views %u, frame_state %u, head_pose %u", session.vr.vr_status_calls,
        session.vr.views_calls, session.vr.vr_frame_state_calls, session.vr.vr_head_pose_calls);
  if (session.layers_calls)
    Log("PSXR_SET_LAYERS: %u calls, %u taken by the Diorama", session.layers_calls, session.layers_shown);

  SignalSnapshot sig_after;
  sig_after.Take();
  DiffSignals("left installed after retro_deinit", sig_before, sig_after);

  const std::vector<std::string> threads = ThreadNames();
  if (threads.size() != threads_before)
  {
    std::string names;
    for (const std::string& n : threads)
      names += " " + n;
    Log("THREADS LEFT: %zu now vs %zu before:%s", threads.size(), threads_before, names.c_str());
  }
  else
  {
    Log("threads back to %zu", threads_before);
  }

  if (s_opt.restore_signals)
  {
    sig_before.Restore();
    Log("signal handlers restored to the pre-load set");
  }

  if (s_opt.keep_loaded)
  {
    s_kept_handles[spec.core] = c.handle; // reference kept: the next dlopen of the same path gets the same statics
    Log("kept loaded");
  }
  else
  {
    const int rc = dlclose(c.handle);
    void* again = dlopen(spec.core.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
    Log("dlclose: rc %d, still loaded (RTLD_NOLOAD) %s, still mapped %s", rc, again ? "YES" : "no",
        Mapped(spec.core) ? "YES" : "no");
    if (again)
      dlclose(again);
    const std::vector<std::string> after = ThreadNames();
    std::string names;
    for (const std::string& n : after)
      names += " " + n;
    Log("threads after dlclose: %zu (before load %zu):%s", after.size(), threads_before, names.c_str());
  }

  {
    DeviceGuard lock;
    if (s_vk.device)
      s_vk.DeviceWaitIdle(s_vk.device);
  }

  {
    std::lock_guard lock(end_mutex);
    end_message = session.vr.last_message;
  }
  const bool pass = ok && image_ok && session.device_mismatches == 0;
  Log("result: %s (device mismatches %u, destroy_device calls %u, vvl errors so far %u)", pass ? "PASS" : "FAIL",
      session.device_mismatches, session.destroy_device_calls, s_validation_errors[s_tag]);
  s_tag = "host";
  s_session = nullptr;
  s_core = nullptr;
  return pass;
}

} // namespace PSXR::Libretro
