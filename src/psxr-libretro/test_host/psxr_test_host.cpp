// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// Headless libretro test host for PSXR. One process, one VkInstance and one VkDevice, several cores in turn.
//
// The host makes the instance and (in shared mode) the device before any core loads, with the union of what the
// cores ask for. Each core then gets that device whichever way it negotiates:
//  - negotiation v2 (create_device2): our create_device_wrapper returns the shared device;
//  - negotiation v1 (create_device): the core calls vkCreateDevice through the get_instance_proc_addr we hand it,
//    which returns the shared device (vkDestroyDevice/vkDestroyInstance on shared handles are no-ops);
//  - no negotiation: the device goes straight into retro_hw_render_interface_vulkan.
// Every request is checked against the shared device (extensions, queues, features) and mismatches are logged.
//
// --probe instead lets each core create its own device (passed through, destroyed after the run) and logs the full
// create info, which is how the union table below was built.
//
//   psxr_test_host [global options] --run key=value... [--run key=value...]
//     global: --sys DIR --save DIR --validate --probe --keep-loaded --no-restore-signals
//     run:    core=PATH game=PATH frames=N png=PATH opt=KEY=VALUE (repeatable)
//             variant=NAME:key=value,... (repeatable; options, or yaw, pitch, ipd, x, z of the head) vframes=N: the
//             end's state again for each, N frames on, PNG <png>-NAME.png
//             press=FRAME:LEN:btn+btn (repeatable)  mash=FROM:TO:PERIOD:btn+btn (repeatable)
//             vr=off|stereo|hmd  vrtest=PREFIX (pose/stereo experiment at the end, PNGs PREFIX-*.png)
//             immtest=PREFIX (PS1 Immersive: head pose against the game's picture, PNGs PREFIX-*.png)
//             hud=X:Y:W:H (immtest: a 2D rectangle of the frame that must not change; combotest: in each eye)
//             combotest=PREFIX (PS1 Geometry 3D + Immersive together: every combination, PNGs PREFIX-*.png)
//             poses=refuse (answer false to PSXR_SET_VIEW_POSES)  hud2d=1 (combotest: hud= must not move)
//             layers=refuse (answer false to PSXR_SET_LAYERS)  layercheck=N (every N frames: the layers put back
//             together must be the shown frame, each pixel opaque in exactly one layer; PNG dumps: <png>-layer*.png)
//             state_at=N state=PATH (save a state at frame N) | load_state=PATH (load before frame 0)
//             cheat=FRAME:CODE (retro_cheat_set before that frame, "80012345 0001+..."; CODE reset: retro_cheat_reset)
//             peek=FRAME:ADDR:VALUE16 (hex; system RAM's 16 bits at ADDR after that frame must be VALUE16; ADDR an
//             offset into the core's RETRO_MEMORY_SYSTEM_RAM, or a PS1 address)
//             seconds=S (run for S s of wall time; frames= still caps it) idle_us=N (sleep after a duped frame)
//   psxr_test_host <core.so> <game> <system dir> <save dir> <frames> <out.png> [--no-serialize]   (old form)
//
// Exit code 0 when every run loaded, presented frames and dumped a non-black frame.

#include "libretro.h"

#define VK_NO_PROTOTYPES
#include "vulkan/vulkan.h"

#include "libretro_vulkan.h"
#include "psxr_libretro_vr.h"
#include "../psxr_libretro_layers.h"
#include "../psxr_libretro_depth.h"

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <thread>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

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
// Global options
//////////////////////////////////////////////////////////////////////////

struct Options
{
  std::string system_dir;
  std::string save_dir;
  bool validate = false;
  bool probe = false;
  bool keep_loaded = false;
  bool restore_signals = true;
};
Options s_opt;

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
  std::mutex queue_mutex;
};
Vk s_vk;

std::map<std::string, unsigned> s_validation_errors;   // per core tag
std::map<std::string, unsigned> s_validation_warnings; // per core tag
std::map<int32_t, unsigned> s_validation_seen;         // message id -> count

VKAPI_ATTR VkBool32 VKAPI_CALL DebugMessenger(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                              VkDebugUtilsMessageTypeFlagsEXT types,
                                              const VkDebugUtilsMessengerCallbackDataEXT* data, void* user)
{
  const bool error = (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0;
  (error ? s_validation_errors : s_validation_warnings)[s_tag]++;
  // Print the first three of each message id, count the rest.
  if (s_validation_seen[data->messageIdNumber]++ < 3)
  {
    std::fprintf(stderr, "[vvl:%s:%s] %s\n", s_tag.c_str(), error ? "ERROR" : "warn",
                 data->pMessage ? data->pMessage : "");
  }
  return VK_FALSE;
}

bool LoadVulkan()
{
  Vk& vk = s_vk;
  vk.loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!vk.loader)
  {
    Log("dlopen(libvulkan.so.1) failed: %s", dlerror());
    return false;
  }
  vk.GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(vk.loader, "vkGetInstanceProcAddr"));
  if (!vk.GetInstanceProcAddr)
    return false;
  vk.CreateInstance = reinterpret_cast<PFN_vkCreateInstance>(vk.GetInstanceProcAddr(nullptr, "vkCreateInstance"));
  vk.EnumerateInstanceVersion =
    reinterpret_cast<PFN_vkEnumerateInstanceVersion>(vk.GetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));
  return vk.CreateInstance != nullptr;
}

template<typename T>
void LoadInstanceFunc(T& ptr, const char* name)
{
  ptr = reinterpret_cast<T>(s_vk.GetInstanceProcAddr(s_vk.instance, name));
  if (!ptr)
    Log("missing instance function %s", name);
}

template<typename T>
void LoadDeviceFunc(T& ptr, const char* name)
{
  ptr = reinterpret_cast<T>(s_vk.GetDeviceProcAddr(s_vk.device, name));
  if (!ptr)
    Log("missing device function %s", name);
}

bool CreateInstance()
{
  Vk& vk = s_vk;

  // PPSSPP adopts an instance and assumes min(loader version, 1.4) for it (VulkanContext::DetectInstanceApiVersion),
  // so the instance is made at that version too.
  uint32_t loader_version = VK_API_VERSION_1_0;
  if (vk.EnumerateInstanceVersion)
    vk.EnumerateInstanceVersion(&loader_version);
  vk.api_version = std::min<uint32_t>(loader_version & 0xFFFFF000u, VK_API_VERSION_1_4);

  VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "psxr_test_host";
  app.pEngineName = "PSXR";
  app.apiVersion = vk.api_version;

  std::vector<const char*> layers;
  // VK_KHR_surface: PPSSPP enables VK_KHR_swapchain and friends on the device, which depend on it.
  std::vector<const char*> extensions = {VK_KHR_SURFACE_EXTENSION_NAME};
  if (s_opt.validate)
  {
    layers.push_back("VK_LAYER_KHRONOS_validation");
    extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  }

  VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ici.pApplicationInfo = &app;
  ici.enabledLayerCount = static_cast<uint32_t>(layers.size());
  ici.ppEnabledLayerNames = layers.data();
  ici.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
  ici.ppEnabledExtensionNames = extensions.data();
  const VkResult res = vk.CreateInstance(&ici, nullptr, &vk.instance);
  if (res != VK_SUCCESS)
  {
    Log("vkCreateInstance failed: %d", static_cast<int>(res));
    return false;
  }
  Log("instance api %u.%u%s", VK_API_VERSION_MAJOR(vk.api_version), VK_API_VERSION_MINOR(vk.api_version),
      s_opt.validate ? ", validation layer on" : "");

  LoadInstanceFunc(vk.DestroyInstance, "vkDestroyInstance");
  LoadInstanceFunc(vk.EnumeratePhysicalDevices, "vkEnumeratePhysicalDevices");
  LoadInstanceFunc(vk.GetPhysicalDeviceProperties, "vkGetPhysicalDeviceProperties");
  LoadInstanceFunc(vk.GetPhysicalDeviceFeatures2, "vkGetPhysicalDeviceFeatures2");
  LoadInstanceFunc(vk.GetPhysicalDeviceQueueFamilyProperties, "vkGetPhysicalDeviceQueueFamilyProperties");
  LoadInstanceFunc(vk.GetPhysicalDeviceMemoryProperties, "vkGetPhysicalDeviceMemoryProperties");
  LoadInstanceFunc(vk.EnumerateDeviceExtensionProperties, "vkEnumerateDeviceExtensionProperties");
  LoadInstanceFunc(vk.CreateDevice, "vkCreateDevice");
  LoadInstanceFunc(vk.GetDeviceProcAddr, "vkGetDeviceProcAddr");

  if (s_opt.validate)
  {
    LoadInstanceFunc(vk.CreateDebugUtilsMessengerEXT, "vkCreateDebugUtilsMessengerEXT");
    LoadInstanceFunc(vk.DestroyDebugUtilsMessengerEXT, "vkDestroyDebugUtilsMessengerEXT");
    VkDebugUtilsMessengerCreateInfoEXT mci = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    mci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    mci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    mci.pfnUserCallback = DebugMessenger;
    if (vk.CreateDebugUtilsMessengerEXT)
      vk.CreateDebugUtilsMessengerEXT(vk.instance, &mci, nullptr, &vk.messenger);
  }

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
    if (want && std::strstr(props.deviceName, want))
      vk.gpu = gpu;
  }

  VkPhysicalDeviceProperties props;
  vk.GetPhysicalDeviceProperties(vk.gpu, &props);
  vk.device_version = std::min<uint32_t>(vk.api_version, props.apiVersion & 0xFFFFF000u);
  Log("GPU: %s (device api %u.%u, effective %u.%u)", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
      VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_MAJOR(vk.device_version),
      VK_API_VERSION_MINOR(vk.device_version));

  uint32_t ext_count = 0;
  vk.EnumerateDeviceExtensionProperties(vk.gpu, nullptr, &ext_count, nullptr);
  std::vector<VkExtensionProperties> exts(ext_count);
  vk.EnumerateDeviceExtensionProperties(vk.gpu, nullptr, &ext_count, exts.data());
  for (const VkExtensionProperties& e : exts)
    vk.available_device_extensions.insert(e.extensionName);
  return true;
}

//////////////////////////////////////////////////////////////////////////
// Feature structs: what the host knows how to check and enable
//////////////////////////////////////////////////////////////////////////

struct FeatureStruct
{
  VkStructureType stype;
  size_t size;
  const char* name;
  const char* extension; // nullptr: core-only struct
  uint32_t promoted;     // core version that has it (0: extension only)
};

#define FS(stype, type, ext, promoted) {stype, sizeof(type), #type, ext, promoted}
const FeatureStruct kFeatureStructs[] = {
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, VkPhysicalDeviceVulkan11Features, nullptr, VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, VkPhysicalDeviceVulkan12Features, nullptr, VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, VkPhysicalDeviceVulkan13Features, nullptr, VK_API_VERSION_1_3),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES, VkPhysicalDeviceVulkan14Features, nullptr, VK_API_VERSION_1_4),
  // Promoted to 1.1
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES, VkPhysicalDevice16BitStorageFeatures, "VK_KHR_16bit_storage", VK_API_VERSION_1_1),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES, VkPhysicalDeviceMultiviewFeatures, "VK_KHR_multiview", VK_API_VERSION_1_1),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES, VkPhysicalDeviceVariablePointersFeatures, "VK_KHR_variable_pointers", VK_API_VERSION_1_1),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES, VkPhysicalDeviceSamplerYcbcrConversionFeatures, "VK_KHR_sampler_ycbcr_conversion", VK_API_VERSION_1_1),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES, VkPhysicalDeviceShaderDrawParametersFeatures, "VK_KHR_shader_draw_parameters", VK_API_VERSION_1_1),
  // Promoted to 1.2
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES, VkPhysicalDevice8BitStorageFeatures, "VK_KHR_8bit_storage", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES, VkPhysicalDeviceShaderAtomicInt64Features, "VK_KHR_shader_atomic_int64", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES, VkPhysicalDeviceShaderFloat16Int8Features, "VK_KHR_shader_float16_int8", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES, VkPhysicalDeviceDescriptorIndexingFeatures, "VK_EXT_descriptor_indexing", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES, VkPhysicalDeviceScalarBlockLayoutFeatures, "VK_EXT_scalar_block_layout", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES, VkPhysicalDeviceImagelessFramebufferFeatures, "VK_KHR_imageless_framebuffer", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_UNIFORM_BUFFER_STANDARD_LAYOUT_FEATURES, VkPhysicalDeviceUniformBufferStandardLayoutFeatures, "VK_KHR_uniform_buffer_standard_layout", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_EXTENDED_TYPES_FEATURES, VkPhysicalDeviceShaderSubgroupExtendedTypesFeatures, "VK_KHR_shader_subgroup_extended_types", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES, VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures, "VK_KHR_separate_depth_stencil_layouts", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES, VkPhysicalDeviceHostQueryResetFeatures, "VK_EXT_host_query_reset", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES, VkPhysicalDeviceTimelineSemaphoreFeatures, "VK_KHR_timeline_semaphore", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES, VkPhysicalDeviceBufferDeviceAddressFeatures, "VK_KHR_buffer_device_address", VK_API_VERSION_1_2),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES, VkPhysicalDeviceVulkanMemoryModelFeatures, "VK_KHR_vulkan_memory_model", VK_API_VERSION_1_2),
  // Promoted to 1.3
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES, VkPhysicalDeviceDynamicRenderingFeatures, "VK_KHR_dynamic_rendering", VK_API_VERSION_1_3),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES, VkPhysicalDeviceSynchronization2Features, "VK_KHR_synchronization2", VK_API_VERSION_1_3),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_FEATURES, VkPhysicalDeviceMaintenance4Features, "VK_KHR_maintenance4", VK_API_VERSION_1_3),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES, VkPhysicalDeviceShaderDemoteToHelperInvocationFeatures, "VK_EXT_shader_demote_to_helper_invocation", VK_API_VERSION_1_3),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES, VkPhysicalDevicePipelineCreationCacheControlFeatures, "VK_EXT_pipeline_creation_cache_control", VK_API_VERSION_1_3),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES, VkPhysicalDeviceSubgroupSizeControlFeatures, "VK_EXT_subgroup_size_control", VK_API_VERSION_1_3),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES, VkPhysicalDeviceImageRobustnessFeatures, "VK_EXT_image_robustness", VK_API_VERSION_1_3),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TERMINATE_INVOCATION_FEATURES, VkPhysicalDeviceShaderTerminateInvocationFeatures, "VK_KHR_shader_terminate_invocation", VK_API_VERSION_1_3),
  // Promoted to 1.4
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES, VkPhysicalDeviceDynamicRenderingLocalReadFeatures, "VK_KHR_dynamic_rendering_local_read", VK_API_VERSION_1_4),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES, VkPhysicalDeviceLineRasterizationFeatures, "VK_EXT_line_rasterization", VK_API_VERSION_1_4),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES, VkPhysicalDeviceIndexTypeUint8Features, "VK_EXT_index_type_uint8", VK_API_VERSION_1_4),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES, VkPhysicalDeviceMaintenance5Features, "VK_KHR_maintenance5", VK_API_VERSION_1_4),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES, VkPhysicalDeviceMaintenance6Features, "VK_KHR_maintenance6", VK_API_VERSION_1_4),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES, VkPhysicalDeviceVertexAttributeDivisorFeatures, "VK_EXT_vertex_attribute_divisor", VK_API_VERSION_1_4),
  // Extension only
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT, VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT, "VK_EXT_fragment_shader_interlock", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT, VkPhysicalDeviceProvokingVertexFeaturesEXT, "VK_EXT_provoking_vertex", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_FEATURES_EXT, VkPhysicalDeviceRasterizationOrderAttachmentAccessFeaturesEXT, "VK_EXT_rasterization_order_attachment_access", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_FEATURES_EXT, VkPhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT, "VK_EXT_attachment_feedback_loop_layout", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_DYNAMIC_STATE_FEATURES_EXT, VkPhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT, "VK_EXT_attachment_feedback_loop_dynamic_state", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_COMPRESSION_CONTROL_FEATURES_EXT, VkPhysicalDeviceImageCompressionControlFeaturesEXT, "VK_EXT_image_compression_control", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT, VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT, "VK_EXT_swapchain_maintenance1", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT, VkPhysicalDeviceCustomBorderColorFeaturesEXT, "VK_EXT_custom_border_color", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT, VkPhysicalDeviceDepthClipEnableFeaturesEXT, "VK_EXT_depth_clip_enable", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT, VkPhysicalDeviceExtendedDynamicStateFeaturesEXT, "VK_EXT_extended_dynamic_state", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT, VkPhysicalDeviceRobustness2FeaturesEXT, "VK_EXT_robustness2", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR, VkPhysicalDevicePresentIdFeaturesKHR, "VK_KHR_present_id", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR, VkPhysicalDevicePresentWaitFeaturesKHR, "VK_KHR_present_wait", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_MODE_FIFO_LATEST_READY_FEATURES_KHR, VkPhysicalDevicePresentModeFifoLatestReadyFeaturesKHR, "VK_KHR_present_mode_fifo_latest_ready", 0),
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT, VkPhysicalDeviceFaultFeaturesEXT, "VK_EXT_device_fault", 0),
};
#undef FS

const FeatureStruct* FindFeatureStruct(VkStructureType stype)
{
  for (const FeatureStruct& fs : kFeatureStructs)
  {
    if (fs.stype == stype)
      return &fs;
  }
  return nullptr;
}

// Feature structs are { sType, pNext, VkBool32... }.
constexpr size_t kFeatureHeader = offsetof(VkPhysicalDeviceMultiviewFeatures, multiview);
size_t BoolCount(size_t size)
{
  return (size - kFeatureHeader) / sizeof(VkBool32);
}
VkBool32* Bools(void* s)
{
  return reinterpret_cast<VkBool32*>(static_cast<uint8_t*>(s) + kFeatureHeader);
}
const VkBool32* Bools(const void* s)
{
  return reinterpret_cast<const VkBool32*>(static_cast<const uint8_t*>(s) + kFeatureHeader);
}

// Features the host never turns on by itself: robustness costs speed, and no core asked for it in the probes.
void ClearExcluded(VkStructureType stype, void* s)
{
  switch (stype)
  {
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2:
      static_cast<VkPhysicalDeviceFeatures2*>(s)->features.robustBufferAccess = VK_FALSE;
      break;
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES:
      static_cast<VkPhysicalDeviceVulkan13Features*>(s)->robustImageAccess = VK_FALSE;
      break;
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES:
      static_cast<VkPhysicalDeviceImageRobustnessFeatures*>(s)->robustImageAccess = VK_FALSE;
      break;
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT:
    {
      // nullDescriptor stays: ARMSX2 asks for it.
      auto* r = static_cast<VkPhysicalDeviceRobustness2FeaturesEXT*>(s);
      r->robustBufferAccess2 = r->robustImageAccess2 = VK_FALSE;
      break;
    }
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES:
      // Protected memory needs protected-capable queues; nothing here uses it.
      static_cast<VkPhysicalDeviceVulkan11Features*>(s)->protectedMemory = VK_FALSE;
      break;
    default:
      break;
  }
}

// Supported bits for one struct type, queried on its own.
std::vector<uint8_t> QuerySupported(const FeatureStruct& fs)
{
  std::vector<uint8_t> s(fs.size, 0);
  reinterpret_cast<VkBaseOutStructure*>(s.data())->sType = fs.stype;
  VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  f2.pNext = s.data();
  s_vk.GetPhysicalDeviceFeatures2(s_vk.gpu, &f2);
  return s;
}

// What the cores asked for in --probe on the desktop (RTX 3080, NVIDIA 1.4), filtered by what the device has. Cores
// pick extensions by availability, so another GPU (Turnip on the Frame) needs its own probe. PSXR's XR host adds the
// OpenXR runtime's xrGetVulkanDeviceExtensionsKHR list to this.
const char* const kUnionExtensions[] = {
  // PS1 (DuckStation)
  "VK_EXT_memory_budget", "VK_KHR_get_memory_requirements2", "VK_KHR_bind_memory2", "VK_KHR_dedicated_allocation",
  "VK_KHR_driver_properties", "VK_KHR_depth_stencil_resolve", "VK_KHR_create_renderpass2", "VK_KHR_dynamic_rendering",
  "VK_KHR_dynamic_rendering_local_read", "VK_KHR_push_descriptor", "VK_EXT_external_memory_host",
  "VK_EXT_fragment_shader_interlock", "VK_KHR_maintenance4", "VK_EXT_rasterization_order_attachment_access",
  // PS2 (ARMSX2); swapchain_maintenance1 left out (needs instance VK_EXT_surface_maintenance1; ARMSX2 only takes it
  // when present)
  "VK_KHR_push_descriptor", "VK_EXT_provoking_vertex", "VK_KHR_calibrated_timestamps",
  "VK_EXT_attachment_feedback_loop_layout", "VK_EXT_line_rasterization", "VK_EXT_device_fault",
  "VK_EXT_descriptor_indexing", "VK_KHR_vulkan_memory_model", "VK_EXT_robustness2",
  // PS2 on Turnip (Frame, Adreno 750): without the dynamic-state one the core still declares feedback loops per draw
  // and calls vkCmdSetAttachmentFeedbackLoopEnableEXT through a null pointer
  "VK_EXT_attachment_feedback_loop_dynamic_state", "VK_EXT_image_compression_control",
  // PSP (PPSSPP): it asks for the swapchain set even with no surface; a windowed PSXR needs them anyway
  "VK_KHR_swapchain", "VK_KHR_present_id", "VK_KHR_present_wait", "VK_KHR_present_mode_fifo_latest_ready",
};

bool HaveExtension(const std::vector<std::string>& list, const char* name)
{
  return std::find(list.begin(), list.end(), name) != list.end();
}

// Chain of feature structs for the shared device: everything supported in Vulkan11..14 (up to the device version)
// and in the extension-only structs of enabled extensions, minus ClearExcluded.
struct FeatureChain
{
  VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  std::vector<std::vector<uint8_t>> structs;

  void Build(const std::vector<std::string>& extensions)
  {
    for (const FeatureStruct& fs : kFeatureStructs)
    {
      bool want;
      if (!fs.extension)
        want = s_vk.device_version >= fs.promoted; // VulkanXYFeatures
      else if (fs.promoted && s_vk.device_version >= fs.promoted)
        want = false; // covered by VulkanXYFeatures; the spec forbids both in one chain
      else
        want = HaveExtension(extensions, fs.extension);
      if (fs.stype == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES ||
          fs.stype == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES)
        want = s_vk.device_version >= VK_API_VERSION_1_2;
      if (want)
      {
        structs.push_back(std::vector<uint8_t>(fs.size, 0));
        reinterpret_cast<VkBaseOutStructure*>(structs.back().data())->sType = fs.stype;
      }
    }
    void** next = &f2.pNext;
    for (auto& s : structs)
    {
      *next = s.data();
      next = reinterpret_cast<void**>(&reinterpret_cast<VkBaseOutStructure*>(s.data())->pNext);
    }
    s_vk.GetPhysicalDeviceFeatures2(s_vk.gpu, &f2);
    ClearExcluded(f2.sType, &f2);
    for (auto& s : structs)
      ClearExcluded(reinterpret_cast<VkBaseOutStructure*>(s.data())->sType, s.data());
  }
};

void LogCreateInfo(const VkDeviceCreateInfo* ci)
{
  Log("  %u extensions:", ci->enabledExtensionCount);
  for (uint32_t i = 0; i < ci->enabledExtensionCount; i++)
    Log("    %s", ci->ppEnabledExtensionNames[i]);
  for (uint32_t i = 0; i < ci->queueCreateInfoCount; i++)
    Log("  queue family %u x%u", ci->pQueueCreateInfos[i].queueFamilyIndex, ci->pQueueCreateInfos[i].queueCount);

  auto log_bools = [](const char* name, const VkBool32* b, size_t n) {
    std::string on;
    for (size_t i = 0; i < n; i++)
    {
      if (b[i])
        on += " " + std::to_string(i);
    }
    Log("  %s: %s", name, on.empty() ? "(none)" : on.c_str());
  };
  if (ci->pEnabledFeatures)
    log_bools("VkPhysicalDeviceFeatures fields on", reinterpret_cast<const VkBool32*>(ci->pEnabledFeatures),
              sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32));
  for (auto* s = static_cast<const VkBaseInStructure*>(ci->pNext); s; s = s->pNext)
  {
    if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
    {
      log_bools("VkPhysicalDeviceFeatures2 fields on",
                reinterpret_cast<const VkBool32*>(&reinterpret_cast<const VkPhysicalDeviceFeatures2*>(s)->features),
                sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32));
      continue;
    }
    const FeatureStruct* fs = FindFeatureStruct(s->sType);
    if (fs)
      log_bools(fs->name, Bools(s), BoolCount(fs->size));
    else
      Log("  pNext sType %d (not a feature struct the host knows)", static_cast<int>(s->sType));
  }
}

// Is a core's device request a subset of the shared device? Returns the number of mismatches.
unsigned CheckRequest(VkPhysicalDevice gpu, const VkDeviceCreateInfo* ci)
{
  unsigned bad = 0;
  if (gpu != s_vk.gpu)
  {
    Log("  MISMATCH: core picked another physical device");
    bad++;
  }
  for (uint32_t i = 0; i < ci->enabledExtensionCount; i++)
  {
    if (!HaveExtension(s_vk.device_extensions, ci->ppEnabledExtensionNames[i]))
    {
      Log("  MISMATCH: extension %s not on the shared device", ci->ppEnabledExtensionNames[i]);
      bad++;
    }
  }
  for (uint32_t i = 0; i < ci->queueCreateInfoCount; i++)
  {
    const VkDeviceQueueCreateInfo& q = ci->pQueueCreateInfos[i];
    bool ok = false;
    for (auto [family, count] : s_vk.device_queues)
      ok |= (family == q.queueFamilyIndex && count >= q.queueCount);
    if (!ok)
    {
      Log("  MISMATCH: queue family %u x%u not on the shared device", q.queueFamilyIndex, q.queueCount);
      bad++;
    }
  }

  // Features: requested must be supported and not one the host leaves off. Since the host enables every supported
  // feature of every struct it chains (minus ClearExcluded), that makes it a subset.
  auto check = [&](const char* name, VkStructureType stype, const VkBool32* req, size_t n) {
    const FeatureStruct* fs = FindFeatureStruct(stype);
    std::vector<uint8_t> sup;
    const VkBool32* sup_bools;
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    if (stype == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
    {
      s_vk.GetPhysicalDeviceFeatures2(s_vk.gpu, &f2);
      ClearExcluded(stype, &f2);
      sup_bools = reinterpret_cast<const VkBool32*>(&f2.features);
    }
    else
    {
      sup = QuerySupported(*fs);
      ClearExcluded(stype, sup.data());
      sup_bools = Bools(sup.data());
      if (fs->extension && !(fs->promoted && s_vk.device_version >= fs->promoted) &&
          !HaveExtension(s_vk.device_extensions, fs->extension))
      {
        Log("  MISMATCH: %s chained but %s is not on the shared device", name, fs->extension);
        bad++;
      }
    }
    for (size_t i = 0; i < n; i++)
    {
      if (req[i] && !sup_bools[i])
      {
        Log("  MISMATCH: %s field %zu requested, not enabled on the shared device", name, i);
        bad++;
      }
    }
  };
  if (ci->pEnabledFeatures)
    check("VkPhysicalDeviceFeatures", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
          reinterpret_cast<const VkBool32*>(ci->pEnabledFeatures), sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32));
  for (auto* s = static_cast<const VkBaseInStructure*>(ci->pNext); s; s = s->pNext)
  {
    if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
    {
      check("VkPhysicalDeviceFeatures2", s->sType,
            reinterpret_cast<const VkBool32*>(&reinterpret_cast<const VkPhysicalDeviceFeatures2*>(s)->features),
            sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32));
    }
    else if (const FeatureStruct* fs = FindFeatureStruct(s->sType))
    {
      check(fs->name, s->sType, Bools(s), BoolCount(fs->size));
    }
    else
    {
      Log("  UNCHECKED: pNext sType %d", static_cast<int>(s->sType));
    }
  }
  return bad;
}

void LoadDeviceFunctions()
{
  Vk& vk = s_vk;
  LoadDeviceFunc(vk.DestroyDevice, "vkDestroyDevice");
  LoadDeviceFunc(vk.DeviceWaitIdle, "vkDeviceWaitIdle");
  LoadDeviceFunc(vk.GetDeviceQueue, "vkGetDeviceQueue");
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
}

uint32_t GraphicsQueueFamily()
{
  uint32_t count = 0;
  s_vk.GetPhysicalDeviceQueueFamilyProperties(s_vk.gpu, &count, nullptr);
  std::vector<VkQueueFamilyProperties> props(count);
  s_vk.GetPhysicalDeviceQueueFamilyProperties(s_vk.gpu, &count, props.data());
  for (uint32_t i = 0; i < count; i++)
  {
    if ((props[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
        (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))
      return i;
  }
  return 0;
}

// The shared device, made before any core loads.
bool CreateSharedDevice()
{
  Vk& vk = s_vk;
  for (const char* name : kUnionExtensions)
  {
    if (vk.available_device_extensions.count(name))
    {
      if (!HaveExtension(vk.device_extensions, name))
        vk.device_extensions.push_back(name);
    }
    else
    {
      Log("union extension %s not available here, left out", name);
    }
  }

  FeatureChain chain;
  chain.Build(vk.device_extensions);

  // Graphics+compute family, two queues, and one on the first compute-only family with timestamps: PCSX2's
  // GSDeviceVK takes the latter for its spin queue (or a second graphics queue when there is none).
  uint32_t qcount = 0;
  vk.GetPhysicalDeviceQueueFamilyProperties(vk.gpu, &qcount, nullptr);
  std::vector<VkQueueFamilyProperties> qprops(qcount);
  vk.GetPhysicalDeviceQueueFamilyProperties(vk.gpu, &qcount, qprops.data());
  vk.queue_family = GraphicsQueueFamily();
  const uint32_t nqueues = std::min<uint32_t>(2, qprops[vk.queue_family].queueCount);
  static const float priorities[2] = {1.0f, 0.0f};
  std::vector<VkDeviceQueueCreateInfo> qcis;
  VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  qci.queueFamilyIndex = vk.queue_family;
  qci.queueCount = nqueues;
  qci.pQueuePriorities = priorities;
  qcis.push_back(qci);
  vk.device_queues = {{vk.queue_family, nqueues}};
  for (uint32_t i = 0; i < qcount; i++)
  {
    if ((qprops[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && !(qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
        qprops[i].timestampValidBits)
    {
      qci.queueFamilyIndex = i;
      qci.queueCount = 1;
      qci.pQueuePriorities = &priorities[1];
      qcis.push_back(qci);
      vk.device_queues.push_back({i, 1});
      break;
    }
  }

  std::vector<const char*> names;
  for (const std::string& e : vk.device_extensions)
    names.push_back(e.c_str());
  VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dci.pNext = &chain.f2;
  dci.queueCreateInfoCount = static_cast<uint32_t>(qcis.size());
  dci.pQueueCreateInfos = qcis.data();
  dci.enabledExtensionCount = static_cast<uint32_t>(names.size());
  dci.ppEnabledExtensionNames = names.data();

  std::string qdesc;
  for (auto [family, count] : vk.device_queues)
    qdesc += " " + std::to_string(family) + "x" + std::to_string(count);
  Log("shared device: %zu extensions, %zu feature structs, queues%s", names.size(), chain.structs.size() + 1,
      qdesc.c_str());
  for (const char* n : names)
    Log("  %s", n);
  if (std::getenv("PSXR_TEST_VERBOSE"))
    LogCreateInfo(&dci);
  const VkResult res = vk.CreateDevice(vk.gpu, &dci, nullptr, &vk.device);
  if (res != VK_SUCCESS)
  {
    Log("vkCreateDevice (shared) failed: %d", static_cast<int>(res));
    return false;
  }
  vk.device_is_shared = true;
  LoadDeviceFunctions();
  vk.GetDeviceQueue(vk.device, vk.queue_family, 0, &vk.queue);
  return true;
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
  CORE_FUNC(retro_cheat_reset);      // PSXR cheats (optional)
  CORE_FUNC(retro_cheat_set);        // PSXR cheats (optional)
  CORE_FUNC(retro_get_memory_data);  // PSXR cheats: peek= (optional)
  CORE_FUNC(retro_get_memory_size);  // PSXR cheats: peek= (optional)
#undef CORE_FUNC
};

struct Press
{
  unsigned from, to, period, len;
  unsigned mask;
};

struct RunSpec
{
  std::string core, game, png, vrtest, immtest, combotest, state, load_state;
  bool refuse_poses = false; // PSXR_SET_VIEW_POSES answered false
  bool refuse_layers = false; // PSXR_SET_LAYERS answered false
  unsigned layer_check = 0;   // check the layers every N frames
  bool hud_2d = false;       // combotest: the hud= rectangle is a 2D piece (must not move); else only logged
  unsigned hud[4] = {}; // immtest: x, y, w, h of a rectangle that must stay the same
  unsigned frames = 300;
  unsigned state_at = 0;
  std::map<std::string, std::string> options;
  std::multimap<unsigned, std::pair<std::string, std::string>> options_at; // opt_at=FRAME:key=value (live change)
  std::multimap<unsigned, std::string> cheats_at; // cheat=FRAME:CODE (retro_cheat_set, index in order); CODE "reset": retro_cheat_reset
  struct Peek
  {
    unsigned frame, address, value; // peek=FRAME:ADDR:VALUE16 (hex): system RAM's 16 bits there after that frame
  };
  std::vector<Peek> peeks;
  std::vector<Press> presses;
  unsigned vr_status = 0;
  unsigned shots = 0; // PNG every N frames: <png without .png>-<frame>.png
  bool pace = false; // real time at the core's fps (ARMSX2 boots on its own thread while retro_run dupes)
  double seconds = 0.0; // if set: run until this much wall time has passed (frames= still caps it)
  unsigned idle_us = 0; // sleep after a duped frame (unpaced runs: keeps the host from spinning a core)
  struct DiscChange
  {
    unsigned frame, index, hold;
  };
  struct Variant
  {
    std::string name;
    std::vector<std::pair<std::string, std::string>> set; // core options, or yaw, pitch, ipd, x, z (the head's pose)
  };
  std::vector<Variant> variants; // variant=NAME:key=value,key=value
  unsigned variant_frames = 40;  // vframes=N: frames from the state to each variant's picture
  std::vector<DiscChange> discs; // disc=FRAME:INDEX[:HOLD]: the tray opens at FRAME, disc INDEX goes in, it shuts HOLD frames later
  bool disc_plain = false;       // discapi=plain: no GET_DISK_CONTROL_INTERFACE_VERSION (the plain interface)
};

struct Pose
{
  float yaw_deg = 0.0f;
  float pitch_deg = 0.0f;
  float ipd = 0.064f;
  float x_m = 0.0f; // head moved sideways (world +X, metres)
  float z_m = 0.0f; // and back (world +Z)
};

struct Session
{
  const RunSpec* spec = nullptr;
  Core core;
  retro_hw_render_callback hw = {};
  bool hw_requested = false;
  const retro_hw_render_context_negotiation_interface_vulkan* negotiation = nullptr;
  retro_hw_render_interface_vulkan vk_interface = {};
  bool own_device = false; // probe mode: a device made for this core only
  unsigned device_mismatches = 0;
  unsigned destroy_device_calls = 0;

  retro_vulkan_image last_image = {};
  bool have_image = false;
  unsigned frame_width = 0, frame_height = 0;
  unsigned frames_presented = 0, frames_duped = 0;
  size_t audio_frames = 0;
  unsigned frame = 0;
  unsigned cheat_index = 0; // cheat=: the next retro_cheat_set index

  std::map<std::string, std::string> options;  // host overrides
  std::map<std::string, std::string> defaults; // first value of each SET_VARIABLES entry
  bool options_changed = false;
  std::vector<std::string> option_storage;
  std::map<std::string, std::string> readback; // options the core set (SET_VARIABLE)

  // VR
  unsigned vr_status = 0;
  Pose pose;
  unsigned vr_status_calls = 0, vr_frame_state_calls = 0, vr_head_pose_calls = 0, views_calls = 0;
  std::vector<retro_video_view> views;
  unsigned views_flags = 0;

  // Disc control (SET_DISK_CONTROL_(EXT_)INTERFACE)
  retro_disk_control_ext_callback disk = {};
  const char* disk_api = nullptr;

  // PSXR private calls
  unsigned poses_calls = 0;
  unsigned pose_age[8] = {}; // PSXR_SET_VIEW_POSES by age of the pose (runs), 7: 7 or more
  bool have_poses = false;
  retro_vr_frame_state poses = {}; // last PSXR_SET_VIEW_POSES
  unsigned poses_frame = 0;
  retro_vulkan_image depth_image = {};
  bool have_depth = false;
  bool depth_this_frame = false; // a depth image came with the frame being presented
  bool depth_fresh = false;      // ... with the last presented frame (only that one matches its size)
  unsigned depth_calls = 0;
  unsigned depth_flags = 0;
  // PSXR_SET_LAYERS
  unsigned layers_calls = 0;
  bool have_layers = false;
  retro_vulkan_image layers_image = {};
  unsigned layers_count = 0;
  retro_psxr_layer layers[8] = {};
  unsigned long long layers_serial = 0;
  unsigned layers_frame = 0;
  unsigned layers_w = 0, layers_h = 0; // the shown frame's size when they came
  unsigned present_frame = 0;          // host frame of the last presented picture
  std::map<unsigned, unsigned> layers_count_hist; // layer count -> frames
  unsigned checks = 0, checks_bad = 0;
  size_t check_overlap = 0, check_uncovered = 0, check_mismatch = 0;
  size_t check_same = 0, check_jumped = 0;
  unsigned checks_jump = 0;
  std::vector<uint8_t> last_ids, last_rgba; // the last check's layer of each pixel, and its picture
};
Session* s_session = nullptr;

// get_instance_proc_addr handed to cores: vkCreateDevice returns the shared device.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HostGetInstanceProcAddr(VkInstance instance, const char* name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HostGetDeviceProcAddr(VkDevice device, const char* name);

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

VKAPI_ATTR VkResult VKAPI_CALL HostCreateDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo* ci,
                                                const VkAllocationCallbacks* alloc, VkDevice* out)
{
  *out = DeviceForCore(gpu, ci);
  return *out ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

VKAPI_ATTR void VKAPI_CALL HostDestroyDevice(VkDevice device, const VkAllocationCallbacks* alloc)
{
  if (device == s_vk.device)
  {
    Log("core called vkDestroyDevice on the frontend's device: ignored");
    return;
  }
  reinterpret_cast<PFN_vkDestroyDevice>(s_vk.GetDeviceProcAddr(device, "vkDestroyDevice"))(device, alloc);
}

VKAPI_ATTR void VKAPI_CALL HostDestroyInstance(VkInstance instance, const VkAllocationCallbacks* alloc)
{
  if (instance == s_vk.instance)
  {
    Log("core called vkDestroyInstance on the frontend's instance: ignored");
    return;
  }
  s_vk.DestroyInstance(instance, alloc);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HostGetDeviceProcAddr(VkDevice device, const char* name)
{
  if (!std::strcmp(name, "vkGetDeviceProcAddr"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostGetDeviceProcAddr);
  if (!std::strcmp(name, "vkDestroyDevice"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostDestroyDevice);
  return s_vk.GetDeviceProcAddr(device, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HostGetInstanceProcAddr(VkInstance instance, const char* name)
{
  if (!std::strcmp(name, "vkGetInstanceProcAddr"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostGetInstanceProcAddr);
  if (!std::strcmp(name, "vkGetDeviceProcAddr"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostGetDeviceProcAddr);
  if (!std::strcmp(name, "vkCreateDevice"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostCreateDevice);
  if (!std::strcmp(name, "vkDestroyDevice"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostDestroyDevice);
  if (!std::strcmp(name, "vkDestroyInstance"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostDestroyInstance);
  return s_vk.GetInstanceProcAddr(instance, name);
}

// retro_hw_render_interface_vulkan callbacks.
void SetImage(void* handle, const retro_vulkan_image* image, uint32_t num_semaphores, const VkSemaphore* semaphores,
              uint32_t src_queue_family)
{
  Session& s = *s_session;
  if (num_semaphores)
    Log("set_image with %u semaphores (the host does not wait on them yet)", num_semaphores);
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
  s_vk.queue_mutex.lock();
}
void UnlockQueue(void*)
{
  s_vk.queue_mutex.unlock();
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
    std::lock_guard lock(vk.queue_mutex);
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
// Readback + PNG
//////////////////////////////////////////////////////////////////////////

bool ReadbackImage(const retro_vulkan_image& img, unsigned w, unsigned h, std::vector<uint8_t>* rgba,
                   unsigned layer = 0);

bool ReadbackLastImage(std::vector<uint8_t>* rgba, unsigned* out_w, unsigned* out_h)
{
  Session& s = *s_session;
  if (!s.have_image || s.frame_width == 0)
    return false;
  const VkFormat format = s.last_image.create_info.format;
  if (format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_B8G8R8A8_UNORM)
  {
    Log("unexpected image format %d", static_cast<int>(format));
    return false;
  }
  if (!ReadbackImage(s.last_image, s.frame_width, s.frame_height, rgba))
    return false;
  if (format == VK_FORMAT_B8G8R8A8_UNORM)
  {
    for (size_t i = 0; i < rgba->size(); i += 4)
      std::swap((*rgba)[i], (*rgba)[i + 2]);
  }
  *out_w = s.frame_width;
  *out_h = s.frame_height;
  return true;
}

// Raw texels (4 bytes each: RGBA8 or R32F) of the top-left w x h of an image the core handed over.
bool ReadbackImage(const retro_vulkan_image& img, unsigned w, unsigned h, std::vector<uint8_t>* rgba, unsigned layer)
{
  Session& s = *s_session;
  Vk& vk = s_vk;
  (void)s;
  const VkImage image = img.create_info.image;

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
  barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.oldLayout = img.image_layout;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
  vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                        nullptr, 1, &barrier);

  VkBufferImageCopy region = {};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
  region.imageExtent = {w, h, 1};
  vk.CmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);

  barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.newLayout = img.image_layout;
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

  vk.DestroyCommandPool(vk.device, pool, nullptr);
  vk.DestroyBuffer(vk.device, buffer, nullptr);
  vk.FreeMemory(vk.device, memory, nullptr);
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

bool WritePNG(const std::string& path, const std::vector<uint8_t>& rgba, unsigned w, unsigned h)
{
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

  FILE* fp = std::fopen(path.c_str(), "wb");
  if (!fp)
    return false;
  const bool ok = std::fwrite(png.data(), 1, png.size(), fp) == png.size();
  std::fclose(fp);
  return ok;
}

struct Picture
{
  std::vector<uint8_t> rgba;
  unsigned w = 0, h = 0;
  double lit_percent = 0.0;
  double mean = 0.0;
};

// PSXR_SET_DEPTH_IMAGE: the last depth image (R32F) as numbers and a grey picture (<png>-depth.png, near light).
void GrabDepth(const std::string& png, unsigned w, unsigned h)
{
  Session& s = *s_session;
  if (!s.have_depth || !s.depth_fresh)
    return;
  if (s.depth_image.create_info.format != VK_FORMAT_R32_SFLOAT)
  {
    Log("depth image format %d (only R32F is dumped)", static_cast<int>(s.depth_image.create_info.format));
    return;
  }
  std::vector<uint8_t> raw;
  if (!ReadbackImage(s.depth_image, w, h, &raw))
    return;
  const float* d = reinterpret_cast<const float*>(raw.data());
  const size_t n = static_cast<size_t>(w) * h;
  float lo = 1e30f, hi = -1e30f;
  size_t drawn = 0;
  double sum = 0.0;
  for (size_t i = 0; i < n; i++)
  {
    if (d[i] >= 1.0f)
      continue;
    drawn++;
    lo = std::min(lo, d[i]);
    hi = std::max(hi, d[i]);
    sum += d[i];
  }
  Log("depth %ux%u (flags %u, %u calls): %.1f%% drawn, min %.5f max %.5f mean %.5f", w, h, s.depth_flags,
      s.depth_calls, 100.0 * drawn / n, drawn ? lo : 0.0f, drawn ? hi : 0.0f, drawn ? sum / drawn : 0.0);
  {
    // HUD pixels are written at exactly 0 (PS1 core: 2D over the frame's 3D); in the hud= rectangle and outside.
    size_t zero = 0, zero_in = 0, in = 0;
    const unsigned* r = s.spec->hud;
    for (unsigned y = 0; y < h; y++)
      for (unsigned x = 0; x < w; x++)
      {
        const bool inside = r[2] && x >= r[0] && x < r[0] + r[2] && y >= r[1] && y < r[1] + r[3];
        in += inside;
        if (d[static_cast<size_t>(y) * w + x] == 0.0f)
        {
          zero++;
          zero_in += inside;
        }
      }
    Log("depth at 0 (HUD): %zu pixels (%.2f%%)%s", zero, 100.0 * zero / n,
        r[2] ? (", " + std::to_string(zero_in) + " of " + std::to_string(in) + " in the hud= rectangle").c_str() : "");
  }
  if (png.empty() || !drawn)
    return;
  std::vector<uint8_t> grey(n * 4);
  const float range = hi > lo ? hi - lo : 1.0f;
  for (size_t i = 0; i < n; i++)
  {
    const uint8_t v = d[i] >= 1.0f ? 0 : static_cast<uint8_t>(255.0f - 215.0f * (d[i] - lo) / range);
    grey[i * 4] = grey[i * 4 + 1] = grey[i * 4 + 2] = v;
    if (d[i] == 0.0f)
      grey[i * 4 + 1] = grey[i * 4 + 2] = 0; // HUD: red
    grey[i * 4 + 3] = 255;
  }
  const std::string out = png.substr(0, png.size() - 4) + "-depth.png";
  Log(WritePNG(out, grey, w, h) ? "wrote %s" : "failed to write %s", out.c_str());
}

// PSXR_SET_LAYERS: reads the last layers back and checks them against the shown frame `pic`: put back together
// (each pixel from the one layer it is opaque in) they must be the frame, and no pixel may be opaque in two
// layers or none. With `png`: each layer as <png>-layer<i>-id<id>.png and a map of which layer each pixel is in.
void CheckLayers(const Picture& pic, const std::string& png)
{
  Session& s = *s_session;
  if (!s.have_layers || pic.w == 0)
    return;
  if (s.layers_frame != s.present_frame || s.layers_w != pic.w || s.layers_h != pic.h)
  {
    Log("layers at frame %u are of frame %u (%ux%u), the picture of frame %u (%ux%u): not checked", s.frame,
        s.layers_frame, s.layers_w, s.layers_h, s.present_frame, pic.w, pic.h);
    return;
  }
  const unsigned w = pic.w, h = pic.h, n = s.layers_count;
  std::vector<std::vector<uint8_t>> layer(n);
  for (unsigned i = 0; i < n; i++)
  {
    if (!ReadbackImage(s.layers_image, w, h, &layer[i], i))
    {
      Log("layers: readback of layer %u failed", i);
      return;
    }
  }
  static const uint8_t kMapColour[8][3] = {{40, 40, 120},  {40, 120, 40}, {120, 200, 120}, {160, 120, 40},
                                           {240, 200, 80}, {200, 60, 60}, {255, 140, 140}, {255, 255, 255}};
  std::vector<uint8_t> map(static_cast<size_t>(w) * h * 4, 0);
  std::vector<uint8_t> ids(static_cast<size_t>(w) * h, 255);
  std::vector<size_t> opaque(n, 0);
  size_t overlap = 0, uncovered = 0, mismatch = 0;
  for (size_t p = 0; p < static_cast<size_t>(w) * h; p++)
  {
    int top = -1, count = 0;
    for (unsigned i = 0; i < n; i++)
    {
      if (layer[i][p * 4 + 3] >= 128)
      {
        top = static_cast<int>(i);
        count++;
        opaque[i]++;
      }
    }
    if (count > 1)
      overlap++;
    if (count == 0)
    {
      uncovered++;
      continue;
    }
    const uint8_t* c = &layer[static_cast<size_t>(top)][p * 4];
    const uint8_t* f = &pic.rgba[p * 4];
    if (c[0] != f[0] || c[1] != f[1] || c[2] != f[2])
      mismatch++;
    const unsigned id = s.layers[top].id & 7u;
    ids[p] = static_cast<uint8_t>(id);
    map[p * 4 + 0] = kMapColour[id][0];
    map[p * 4 + 1] = kMapColour[id][1];
    map[p * 4 + 2] = kMapColour[id][2];
    map[p * 4 + 3] = 255;
  }
  s.checks++;
  if (overlap || uncovered || mismatch)
    s.checks_bad++;
  // Pixels that look as they did at the last check but are in another layer: a layer that jumped.
  size_t jumped = 0, same = 0;
  if (s.last_ids.size() == static_cast<size_t>(w) * h && s.last_rgba.size() == pic.rgba.size())
  {
    for (size_t p = 0; p < s.last_ids.size(); p++)
    {
      if (std::memcmp(&s.last_rgba[p * 4], &pic.rgba[p * 4], 3) != 0)
        continue;
      same++;
      jumped += s.last_ids[p] != ids[p];
    }
  }
  s.last_ids = ids;
  s.last_rgba = pic.rgba;
  s.check_same += same;
  s.check_jumped += jumped;
  s.checks_jump += (jumped * 200 > same) ? 1 : 0; // over half a percent of what stood still
  s.check_overlap += overlap;
  s.check_uncovered += uncovered;
  s.check_mismatch += mismatch;

  std::string line;
  for (unsigned i = 0; i < n; i++)
  {
    char part[96];
    const unsigned f = s.layers[i].flags;
    std::snprintf(part, sizeof(part), " [%u: id %u d%.2f%s%s%s %.1f%%]", i, s.layers[i].id, s.layers[i].depth_norm,
                  (f & RETRO_PSXR_LAYER_BACKDROP) ? " backdrop" : "", (f & RETRO_PSXR_LAYER_HUD) ? " HUD" : "",
                  (f & RETRO_PSXR_LAYER_SPRITE) ? " sprite" : "", 100.0 * opaque[i] / (static_cast<double>(w) * h));
    line += part;
  }
  Log("layers at frame %u (serial %llu, sent at frame %u): %u layers%s; %zu pixels in two layers, %zu in none, %zu "
      "not the frame's colour, %zu of %zu that stood still in another layer",
      s.frame, s.layers_serial, s.layers_frame, n, line.c_str(), overlap, uncovered, mismatch, jumped, same);
  if (png.empty())
    return;
  const std::string base = png.substr(0, png.size() - 4);
  for (unsigned i = 0; i < n; i++)
  {
    const std::string out = base + "-layer" + std::to_string(i) + "-id" + std::to_string(s.layers[i].id) + ".png";
    if (!WritePNG(out, layer[i], w, h))
      Log("failed to write %s", out.c_str());
  }
  WritePNG(base + "-layermap.png", map, w, h);
  Log("wrote %u layer PNGs and %s-layermap.png", n, base.c_str());
}

bool Grab(Picture* pic, const std::string& png)
{
  if (!ReadbackLastImage(&pic->rgba, &pic->w, &pic->h))
  {
    Log("no frame to read back");
    return false;
  }
  size_t lit = 0;
  double sum = 0.0;
  for (size_t i = 0; i < pic->rgba.size(); i += 4)
  {
    const unsigned v = pic->rgba[i] + pic->rgba[i + 1] + pic->rgba[i + 2];
    sum += v;
    lit += (v > 24) ? 1 : 0;
  }
  const size_t pixels = static_cast<size_t>(pic->w) * pic->h;
  pic->lit_percent = 100.0 * lit / pixels;
  pic->mean = sum / (3.0 * pixels);
  Log("frame %ux%u: %.1f%% non-black, mean %.1f", pic->w, pic->h, pic->lit_percent, pic->mean);
  if (!png.empty())
    Log(WritePNG(png, pic->rgba, pic->w, pic->h) ? "wrote %s" : "failed to write %s", png.c_str());
  GrabDepth(png, pic->w, pic->h);
  CheckLayers(*pic, png);
  return true;
}

// Mean absolute difference (0-255) and % of pixels off by more than 8, between two rects.
struct Diff
{
  double mad = 0.0;
  double changed_percent = 0.0;
};
Diff Compare(const Picture& a, unsigned ax, unsigned ay, const Picture& b, unsigned bx, unsigned by, unsigned w,
             unsigned h)
{
  Diff d;
  size_t changed = 0;
  double sum = 0.0;
  for (unsigned y = 0; y < h; y++)
  {
    for (unsigned x = 0; x < w; x++)
    {
      const uint8_t* pa = &a.rgba[((ay + y) * a.w + ax + x) * 4];
      const uint8_t* pb = &b.rgba[((by + y) * b.w + bx + x) * 4];
      int m = 0;
      for (int c = 0; c < 3; c++)
      {
        const int dd = std::abs(int(pa[c]) - int(pb[c]));
        sum += dd;
        m = std::max(m, dd);
      }
      changed += (m > 8) ? 1 : 0;
    }
  }
  const double n = static_cast<double>(w) * h;
  d.mad = sum / (3.0 * n);
  d.changed_percent = 100.0 * changed / n;
  return d;
}

//////////////////////////////////////////////////////////////////////////
// libretro callbacks
//////////////////////////////////////////////////////////////////////////

void FillFrameState(retro_vr_frame_state* fs)
{
  const Pose& p = s_session->pose;
  const float yaw = p.yaw_deg * 3.14159265f / 180.0f;
  const float pitch = p.pitch_deg * 3.14159265f / 180.0f;
  // q = yaw (about +Y) * pitch (about +X), stored x, y, z, w.
  const float cy = std::cos(yaw * 0.5f), sy = std::sin(yaw * 0.5f);
  const float cp = std::cos(pitch * 0.5f), sp = std::sin(pitch * 0.5f);
  const float q[4] = {cy * sp, sy * cp, -sy * sp, cy * cp};
  // Right vector of the head = yaw rotation applied to +X.
  const float rx = std::cos(yaw), rz = -std::sin(yaw);
  std::memset(fs, 0, sizeof(*fs));
  for (int eye = 0; eye < 2; eye++)
  {
    retro_vr_eye_state& e = fs->eyes[eye];
    const float side = (eye == 0 ? -0.5f : 0.5f) * p.ipd;
    e.position[0] = rx * side + p.x_m;
    e.position[1] = 1.6f;
    e.position[2] = rz * side + p.z_m;
    std::memcpy(e.orientation, q, sizeof(q));
    for (float& t : e.fov_tan)
      t = 1.0f;
  }
  // Test only: the run's frame number above the defined flags, so PSXR_SET_VIEW_POSES tells how old a pose is.
  fs->flags = s_session->frame << 8;
}

bool Environment(unsigned cmd, void* data)
{
  Session& s = *s_session;
  switch (cmd)
  {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      static_cast<retro_log_callback*>(data)->log = CoreLog;
      return true;

    case RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION:
      if (s.spec->disc_plain)
        return false;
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
      s.disk_api = "plain";
      Log("frame %u: the core controls its discs (plain interface)", s.frame);
      return true;
    }
    case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE:
      s.disk = *static_cast<const retro_disk_control_ext_callback*>(data);
      s.disk_api = "ext";
      Log("frame %u: the core controls its discs (ext interface)", s.frame);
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
      for (auto* v = static_cast<const retro_variable*>(data); v && v->key; v++)
      {
        const char* semi = v->value ? std::strchr(v->value, ';') : nullptr;
        if (!semi)
          continue;
        std::string values = semi + 1;
        values.erase(0, values.find_first_not_of(' '));
        s.defaults[v->key] = values.substr(0, values.find('|'));
      }
      return true;
    }

    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
    case RETRO_ENVIRONMENT_SET_HW_SHARED_CONTEXT:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
      return true;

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

    case RETRO_ENVIRONMENT_SET_VARIABLE:
    {
      // A core setting one of its own options (PS1: psxr_ps1_immersive_ok, psxr_ps1_has_3d). NULL: "supported?".
      const retro_variable* var = static_cast<const retro_variable*>(data);
      if (!var)
        return true;
      if (!var->key || !var->value)
        return false;
      if (s.readback[var->key] != var->value)
        Log("frame %u: core sets %s = %s", s.frame, var->key, var->value);
      s.readback[var->key] = var->value;
      return true;
    }

    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
      *static_cast<bool*>(data) = s.options_changed;
      s.options_changed = false;
      return true;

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

    // Calls 95-98.
    case RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS:
      s.vr_status_calls++;
      *static_cast<unsigned*>(data) = s.vr_status;
      return true;

    case RETRO_ENVIRONMENT_SET_VIDEO_VIEWS:
    {
      s.views_calls++;
      const auto* v = static_cast<const retro_video_views*>(data);
      std::vector<retro_video_view> views(v->views, v->views + v->num_views);
      const bool changed = views.size() != s.views.size() || v->flags != s.views_flags ||
                           !std::equal(views.begin(), views.end(), s.views.begin(), [](auto& a, auto& b) {
                             return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height &&
                                    a.eye == b.eye && a.screen == b.screen;
                           });
      if (changed)
      {
        std::string desc;
        for (const auto& vw : views)
        {
          char buf[96];
          std::snprintf(buf, sizeof(buf), " [screen %u eye %u %u,%u %ux%u]", vw.screen, vw.eye, vw.x, vw.y, vw.width,
                        vw.height);
          desc += buf;
        }
        Log("frame %u: SET_VIDEO_VIEWS %u views, flags %u%s", s.frame, v->num_views, v->flags, desc.c_str());
      }
      s.views = std::move(views);
      s.views_flags = v->flags;
      auto* out = const_cast<retro_video_views*>(v);
      if (s.vr_status & RETRO_VIDEO_VIEWS_STATUS_HMD)
      {
        out->recommended_view_width = 1440;
        out->recommended_view_height = 1440;
      }
      else
      {
        out->recommended_view_width = out->recommended_view_height = 0;
      }
      return true;
    }

    case RETRO_ENVIRONMENT_GET_VR_FRAME_STATE:
      s.vr_frame_state_calls++;
      if (!(s.vr_status & RETRO_VIDEO_VIEWS_STATUS_HMD))
        return false;
      FillFrameState(static_cast<retro_vr_frame_state*>(data));
      return true;

    case RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES:
    {
      s.poses_calls++;
      if (s.spec->refuse_poses || !data)
        return false;
      const auto* fs = static_cast<const retro_vr_frame_state*>(data);
      if (!s.have_poses)
        Log("frame %u: first PSXR_SET_VIEW_POSES (eyes %.4f / %.4f m, fov tan %.3f %.3f %.3f %.3f)", s.frame,
            fs->eyes[0].position[0], fs->eyes[1].position[0], fs->eyes[0].fov_tan[0], fs->eyes[0].fov_tan[1],
            fs->eyes[0].fov_tan[2], fs->eyes[0].fov_tan[3]);
      s.poses = *fs;
      s.have_poses = true;
      s.poses_frame = s.frame;
      {
        // Age of the shown pose in retro_run calls (0: asked for in this run).
        const unsigned age = s.frame - (fs->flags >> 8);
        s.pose_age[std::min(age, 7u)]++;
      }
      return true;
    }

    case RETRO_ENVIRONMENT_PSXR_SET_DEPTH_IMAGE:
    {
      const auto* d = static_cast<const retro_psxr_depth_image*>(data);
      if (!d || d->version != 1 || !d->image)
        return false;
      if (s.depth_calls++ == 0)
        Log("frame %u: first PSXR_SET_DEPTH_IMAGE (format %d, flags %u, near %g far %g)", s.frame,
            static_cast<int>(d->image->create_info.format), d->flags, d->near_z, d->far_z);
      s.depth_image = *d->image;
      s.depth_flags = d->flags;
      s.have_depth = true;
      s.depth_this_frame = true;
      return true;
    }

    case RETRO_ENVIRONMENT_PSXR_SET_LAYERS:
    {
      const auto* in = static_cast<const retro_psxr_layers*>(data);
      if (s.layers_calls++ == 0)
        Log("frame %u: first PSXR_SET_LAYERS v%u, %u layers%s", s.frame, in ? in->version : 0, in ? in->count : 0,
            s.spec->refuse_layers ? " (refused)" : "");
      if (s.spec->refuse_layers)
        return false;
      if (!in || in->version != 1 || !in->image || !in->layers || in->count == 0 || in->count > 8)
      {
        Log("frame %u: bad PSXR_SET_LAYERS", s.frame);
        return true;
      }
      if (in->image->create_info.format != VK_FORMAT_R8G8B8A8_SRGB)
        Log("frame %u: layers in format %d, not RGBA8 sRGB", s.frame, static_cast<int>(in->image->create_info.format));
      s.layers_image = *in->image;
      s.layers_count = in->count;
      std::memcpy(s.layers, in->layers, sizeof(retro_psxr_layer) * in->count);
      s.layers_serial = in->serial;
      s.layers_frame = s.frame;
      s.layers_w = s.frame_width;
      s.layers_h = s.frame_height;
      s.have_layers = true;
      s.layers_count_hist[in->count]++;
      return true;
    }

    case RETRO_ENVIRONMENT_GET_VR_HEAD_POSE:
      // libretro.h defines no payload type for 98; log that a core asked and answer nothing.
      s.vr_head_pose_calls++;
      return false;

    default:
      return false;
  }
}

void VideoRefresh(const void* data, unsigned width, unsigned height, size_t pitch)
{
  Session& s = *s_session;
  if (data == RETRO_HW_FRAME_BUFFER_VALID)
  {
    s.frame_width = width;
    s.frame_height = height;
    s.frames_presented++;
    s.depth_fresh = s.depth_this_frame;
    s.depth_this_frame = false;
    s.present_frame = s.frame;
  }
  else
  {
    s.frames_duped++;
  }
}

void AudioSample(int16_t, int16_t)
{
  s_session->audio_frames++;
}

size_t AudioSampleBatch(const int16_t*, size_t frames)
{
  s_session->audio_frames += frames;
  return frames;
}

void InputPoll()
{
}

unsigned PressedMask()
{
  const Session& s = *s_session;
  unsigned mask = 0;
  for (const Press& p : s.spec->presses)
  {
    if (s.frame < p.from || s.frame > p.to)
      continue;
    if (((s.frame - p.from) % p.period) < p.len)
      mask |= p.mask;
  }
  return mask;
}

int16_t InputState(unsigned port, unsigned device, unsigned index, unsigned id)
{
  if (port != 0 || (device & RETRO_DEVICE_MASK) != RETRO_DEVICE_JOYPAD)
    return 0;
  const unsigned mask = PressedMask();
  if (id == RETRO_DEVICE_ID_JOYPAD_MASK)
    return static_cast<int16_t>(mask);
  return (id < 16 && (mask & (1u << id))) ? 1 : 0;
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
#undef LOAD
  // Optional (PSXR cheats): a core without them still runs.
  c.retro_cheat_reset = reinterpret_cast<decltype(c.retro_cheat_reset)>(dlsym(c.handle, "retro_cheat_reset"));
  c.retro_cheat_set = reinterpret_cast<decltype(c.retro_cheat_set)>(dlsym(c.handle, "retro_cheat_set"));
  c.retro_get_memory_data =
    reinterpret_cast<decltype(c.retro_get_memory_data)>(dlsym(c.handle, "retro_get_memory_data"));
  c.retro_get_memory_size =
    reinterpret_cast<decltype(c.retro_get_memory_size)>(dlsym(c.handle, "retro_get_memory_size"));
  return ok;
}

bool SaveState(const std::string& path)
{
  Core& c = s_session->core;
  const size_t size = c.retro_serialize_size();
  std::vector<uint8_t> state(size);
  if (!size || !c.retro_serialize(state.data(), size))
    return false;
  std::ofstream f(path, std::ios::binary);
  f.write(reinterpret_cast<const char*>(state.data()), static_cast<std::streamsize>(size));
  Log("saved state %s (%zu bytes) at frame %u", path.c_str(), size, s_session->frame);
  return f.good();
}

bool LoadState(const std::string& path)
{
  std::ifstream f(path, std::ios::binary);
  std::vector<uint8_t> state((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  const bool ok = !state.empty() && s_session->core.retro_unserialize(state.data(), state.size());
  Log("load state %s: %s", path.c_str(), ok ? "ok" : "FAILED");
  return ok;
}

void RunFrames(unsigned n)
{
  for (unsigned i = 0; i < n; i++)
  {
    s_session->core.retro_run();
    s_session->frame++;
  }
}

// The S2 experiment: same game frame (state reloaded), different view settings.
bool VRTest(const std::string& prefix)
{
  Session& s = *s_session;
  std::vector<uint8_t> state(s.core.retro_serialize_size());
  if (state.empty() || !s.core.retro_serialize(state.data(), state.size()))
  {
    Log("vrtest: serialize failed");
    return false;
  }

  struct Variant
  {
    const char* name;
    unsigned status;
    Pose pose;
  };
  const unsigned stereo = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO;
  const unsigned hmd = stereo | RETRO_VIDEO_VIEWS_STATUS_HMD;
  const unsigned base = s.vr_status;
  const Variant variants[] = {
    {"flat", 0, {}},                       // frontend shows no views: core falls back to its flat frame
    {"base", base, {}},                    // the run's own mode, head forward, 64 mm IPD
    {"ipd0", base, {0.0f, 0.0f, 0.0f}},    // both eyes at one point: halves should match
    {"yaw25", base, {25.0f, 0.0f, 0.064f}}, // head turned 25 degrees left
    {"pitch15", base, {0.0f, 15.0f, 0.064f}},
  };
  (void)stereo;
  (void)hmd;

  std::map<std::string, Picture> pics;
  for (const Variant& v : variants)
  {
    s.vr_status = v.status;
    s.pose = v.pose;
    if (!s.core.retro_unserialize(state.data(), state.size()))
      Log("vrtest: unserialize failed before %s", v.name);
    RunFrames(8);
    // With a headset, PPSSPP only applies the head pose (to its canvas) on frames it marks TRACKED, and in a 30 fps
    // game that flag flips every other frame: grab the first tracked one.
    for (int extra = 0; extra < 4 && (v.status & RETRO_VIDEO_VIEWS_STATUS_HMD) &&
                        !(s.views_flags & RETRO_VIDEO_VIEWS_FLAG_TRACKED);
         extra++)
      RunFrames(1);
    Picture& pic = pics[v.name];
    if (!Grab(&pic, prefix + "-" + v.name + ".png"))
      return false;

    if (s.views.size() == 2 && s.views[0].eye != s.views[1].eye)
    {
      const retro_video_view& l = s.views[0].eye == RETRO_VIDEO_VIEW_EYE_LEFT ? s.views[0] : s.views[1];
      const retro_video_view& r = s.views[0].eye == RETRO_VIDEO_VIEW_EYE_LEFT ? s.views[1] : s.views[0];
      const unsigned w = std::min(l.width, pic.w / 2), h = std::min(l.height, pic.h);
      const Diff d = Compare(pic, l.x, l.y, pic, r.x, r.y, w, h);
      Log("vrtest %s: views L %u,%u R %u,%u %ux%u flags %u; left vs right: mean abs diff %.2f, %.1f%% pixels differ",
          v.name, l.x, l.y, r.x, r.y, l.width, l.height, s.views_flags, d.mad, d.changed_percent);
    }
    else
    {
      Log("vrtest %s: %zu views (no eye pair), frame %ux%u", v.name, s.views.size(), pic.w, pic.h);
    }
  }

  // Head pose: same eye of the same game frame, before and after turning the head.
  auto compare_left = [&](const char* a, const char* b) {
    const Picture& pa = pics[a];
    const Picture& pb = pics[b];
    if (pa.w != pb.w || pa.h != pb.h)
    {
      Log("vrtest %s vs %s: sizes differ", a, b);
      return;
    }
    const Diff d = Compare(pa, 0, 0, pb, 0, 0, pa.w / 2, pa.h);
    Log("vrtest left eye %s vs %s: mean abs diff %.2f, %.1f%% pixels differ", a, b, d.mad, d.changed_percent);
  };
  compare_left("base", "yaw25");
  compare_left("base", "pitch15");
  {
    // Reproducibility: the same variant twice must match, or the diffs above are noise.
    s.vr_status = base;
    s.pose = {};
    s.core.retro_unserialize(state.data(), state.size());
    RunFrames(8);
    for (int extra = 0; extra < 4 && (base & RETRO_VIDEO_VIEWS_STATUS_HMD) &&
                        !(s.views_flags & RETRO_VIDEO_VIEWS_FLAG_TRACKED);
         extra++)
      RunFrames(1);
    Picture again;
    Grab(&again, prefix + "-base-again.png");
    if (again.w == pics["base"].w && again.h == pics["base"].h)
    {
      const Diff d = Compare(pics["base"], 0, 0, again, 0, 0, again.w, again.h);
      Log("vrtest base vs base-again (noise floor): mean abs diff %.2f, %.1f%% pixels differ", d.mad,
          d.changed_percent);
    }
  }
  Log("vrtest calls: status %u, set_views %u, frame_state %u, head_pose %u", s.vr_status_calls, s.views_calls,
      s.vr_frame_state_calls, s.vr_head_pose_calls);
  return true;
}


// PS1 Immersive: the same game frame (state reloaded) with the head pose moving the game's camera.
// Pose 0 must give the normal picture exactly; yaw and a sideways step must move the 3D scene; the HUD
// rectangle (hud=) must not change.
size_t ExactDiffPixels(const Picture& a, const Picture& b, unsigned x0, unsigned y0, unsigned w, unsigned h)
{
  size_t n = 0;
  for (unsigned y = y0; y < y0 + h && y < a.h; y++)
    for (unsigned x = x0; x < x0 + w && x < a.w; x++)
      n += std::memcmp(&a.rgba[(y * a.w + x) * 4], &b.rgba[(y * b.w + x) * 4], 3) != 0;
  return n;
}

// Horizontal shift of b against a (b(x) ~ a(x - dx)) over rows y0..y1: the dx with the smallest mean abs
// difference over the overlapping columns. Returns that difference in *err.
int BestShift(const Picture& a, const Picture& b, unsigned y0, unsigned y1, int max_shift, double* err)
{
  int best = 0;
  double best_err = 1e30;
  for (int dx = -max_shift; dx <= max_shift; dx++)
  {
    // Columns of b whose source column in a exists; at least a quarter of the width must overlap.
    const int x0 = std::max(0, dx), x1 = std::min(static_cast<int>(a.w), static_cast<int>(a.w) + dx);
    if (x1 - x0 < static_cast<int>(a.w) / 4)
      continue;
    double sum = 0.0;
    size_t n = 0;
    for (unsigned y = y0; y < y1 && y < a.h; y += 2)
    {
      for (int x = x0; x < x1; x += 2)
      {
        const int ax = x - dx;
        if (ax < 0 || ax >= static_cast<int>(a.w))
          continue;
        const uint8_t* pa = &a.rgba[(y * a.w + ax) * 4];
        const uint8_t* pb = &b.rgba[(y * b.w + x) * 4];
        sum += std::abs(int(pa[0]) - int(pb[0])) + std::abs(int(pa[1]) - int(pb[1])) + std::abs(int(pa[2]) - int(pb[2]));
        n++;
      }
    }
    const double e = n ? sum / (3.0 * n) : 1e30;
    if (e < best_err)
    {
      best_err = e;
      best = dx;
    }
  }
  *err = best_err;
  return best;
}

// Vertical shift of b against a (b(y) ~ a(y - dy)) over the middle half of the columns.
int BestShiftV(const Picture& a, const Picture& b, int max_shift, double* err)
{
  int best = 0;
  double best_err = 1e30;
  for (int dy = -max_shift; dy <= max_shift; dy++)
  {
    const int y0 = std::max(0, dy), y1 = std::min(static_cast<int>(a.h), static_cast<int>(a.h) + dy);
    if (y1 - y0 < static_cast<int>(a.h) / 4)
      continue;
    double sum = 0.0;
    size_t n = 0;
    for (int y = y0; y < y1; y += 2)
    {
      for (unsigned x = a.w / 4; x < a.w * 3 / 4; x += 2)
      {
        const uint8_t* pa = &a.rgba[((y - dy) * a.w + x) * 4];
        const uint8_t* pb = &b.rgba[(y * b.w + x) * 4];
        sum += std::abs(int(pa[0]) - int(pb[0])) + std::abs(int(pa[1]) - int(pb[1])) + std::abs(int(pa[2]) - int(pb[2]));
        n++;
      }
    }
    const double e = n ? sum / (3.0 * n) : 1e30;
    if (e < best_err)
    {
      best_err = e;
      best = dy;
    }
  }
  *err = best_err;
  return best;
}

// Shift of the scene between a and b along x (vertical=false) or y: normalized cross-correlation of edge profiles
// (per column or per row: summed luma gradient), so flat areas (sky, sea, clear colour) don't count. *corr: the best
// correlation (1 = same profile).
int ProfileShift(const Picture& a, const Picture& b, bool vertical, int max_shift, double* corr)
{
  auto profile = [&](const Picture& p) {
    const unsigned n = vertical ? p.h : p.w;
    std::vector<double> out(n, 0.0);
    auto luma = [&](unsigned x, unsigned y) {
      const uint8_t* c = &p.rgba[(y * p.w + x) * 4];
      return 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
    };
    for (unsigned y = 0; y + 1 < p.h; y++)
      for (unsigned x = 0; x + 1 < p.w; x++)
      {
        const double g = std::abs(luma(x + 1, y) - luma(x, y)) + std::abs(luma(x, y + 1) - luma(x, y));
        out[vertical ? y : x] += g;
      }
    return out;
  };
  const std::vector<double> pa = profile(a), pb = profile(b);
  const int n = static_cast<int>(pa.size());
  int best = 0;
  double best_corr = -2.0;
  for (int d = -max_shift; d <= max_shift; d++)
  {
    const int i0 = std::max(0, d), i1 = std::min(n, n + d);
    if (i1 - i0 < n / 4)
      continue;
    double ma = 0, mb = 0;
    for (int i = i0; i < i1; i++)
    {
      ma += pa[i - d];
      mb += pb[i];
    }
    ma /= (i1 - i0);
    mb /= (i1 - i0);
    double sab = 0, saa = 0, sbb = 0;
    for (int i = i0; i < i1; i++)
    {
      const double da = pa[i - d] - ma, db = pb[i] - mb;
      sab += da * db;
      saa += da * da;
      sbb += db * db;
    }
    const double c = (saa > 0 && sbb > 0) ? sab / std::sqrt(saa * sbb) : -1.0;
    if (c > best_corr)
    {
      best_corr = c;
      best = d;
    }
  }
  *corr = best_corr;
  return best;
}

bool ImmersiveTest(const std::string& prefix)
{
  Session& s = *s_session;
  std::vector<uint8_t> state(s.core.retro_serialize_size());
  if (state.empty() || !s.core.retro_serialize(state.data(), state.size()))
  {
    Log("immtest: serialize failed");
    return false;
  }
  const unsigned hmd = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO | RETRO_VIDEO_VIEWS_STATUS_HMD;
  s.vr_status = hmd;
  Log("immtest: psxr_ps1_immersive_ok = %s", s.readback.count("psxr_ps1_immersive_ok") ?
                                                s.readback["psxr_ps1_immersive_ok"].c_str() : "(never set)");

  struct Variant
  {
    const char* name;
    const char* immersive;
    const char* fov;
    Pose pose;
  };
  Pose yaw20;
  yaw20.yaw_deg = 20.0f;
  Pose yaw5;
  yaw5.yaw_deg = 5.0f;
  Pose pitch5;
  pitch5.pitch_deg = 5.0f;
  Pose step10;
  step10.x_m = 0.10f;
  Pose both = yaw20;
  both.x_m = 0.10f;
  // Order matters: the core takes its origin from the pose when Immersive is switched on (here: pose 0).
  const Variant variants[] = {
    {"off", "disabled", "game", {}},
    {"pose0", "enabled", "game", {}},
    {"yaw5", "enabled", "game", yaw5},
    {"pitch5", "enabled", "game", pitch5},
    {"yaw20", "enabled", "game", yaw20},
    {"step10", "enabled", "game", step10},
    {"yaw20-step10", "enabled", "game", both},
    {"headset-fov", "enabled", "headset", {}},
    {"headset-fov-yaw20", "enabled", "headset", yaw20},
    {"off-again", "disabled", "game", {}},
  };
  std::map<std::string, Picture> pics;
  std::map<std::string, unsigned> flags;
  for (const Variant& v : variants)
  {
    if (s.options["psxr_ps1_immersive"] != v.immersive || s.options["psxr_ps1_immersive_fov"] != v.fov)
    {
      s.options["psxr_ps1_immersive"] = v.immersive;
      s.options["psxr_ps1_immersive_fov"] = v.fov;
      s.options_changed = true;
    }
    s.pose = v.pose;
    if (!s.core.retro_unserialize(state.data(), state.size()))
      Log("immtest: unserialize failed before %s", v.name);
    RunFrames(12);
    if (!Grab(&pics[v.name], prefix + "-" + v.name + ".png"))
      return false;
    flags[v.name] = s.views.size() == 2 ? s.views_flags : 0;
    Log("immtest %s: %zu views, flags %u (tracked %s)", v.name, s.views.size(), s.views_flags,
        (s.views.size() == 2 && (s.views_flags & RETRO_VIDEO_VIEWS_FLAG_TRACKED)) ? "yes" : "no");
  }

  const Picture& off = pics["off"];
  bool ok = true;
  const unsigned W = off.w, H = off.h;
  auto all = [&](const char* name) {
    const Picture& p = pics[name];
    if (p.w != W || p.h != H)
    {
      Log("immtest %s: size %ux%u differs from off %ux%u", name, p.w, p.h, W, H);
      return;
    }
    const size_t exact = ExactDiffPixels(off, p, 0, 0, W, H);
    const Diff d = Compare(off, 0, 0, p, 0, 0, W, H);
    double e_top, e_bottom;
    const int sh_top = BestShift(off, p, H / 8, H * 3 / 8, static_cast<int>(W * 3 / 4), &e_top);
    const int sh_bottom = BestShift(off, p, H * 5 / 8, H * 7 / 8, static_cast<int>(W * 3 / 4), &e_bottom);
    double e_v, c_x, c_y;
    const int sh_v = BestShiftV(off, p, static_cast<int>(H * 3 / 4), &e_v);
    const int pr_x = ProfileShift(off, p, false, static_cast<int>(W * 3 / 4), &c_x);
    const int pr_y = ProfileShift(off, p, true, static_cast<int>(H * 3 / 4), &c_y);
    Log("immtest off vs %s: %zu pixels differ exactly (%.2f%%), mean abs diff %.2f, %.1f%% off by >8; best "
        "horizontal shift top band %+d px (err %.1f), bottom band %+d px (err %.1f); vertical %+d px (err %.1f); "
        "edge profile shift x %+d px (corr %.2f) y %+d px (corr %.2f)",
        name, exact, 100.0 * exact / (double(W) * H), d.mad, d.changed_percent, sh_top, e_top, sh_bottom, e_bottom,
        sh_v, e_v, pr_x, c_x, pr_y, c_y);
    if (s.spec->hud[2] && s.spec->hud[3])
    {
      const size_t hud = ExactDiffPixels(off, p, s.spec->hud[0], s.spec->hud[1], s.spec->hud[2], s.spec->hud[3]);
      Log("immtest off vs %s: HUD %u,%u %ux%u: %zu pixels differ", name, s.spec->hud[0], s.spec->hud[1],
          s.spec->hud[2], s.spec->hud[3], hud);
    }
  };
  for (const char* name : {"pose0", "yaw5", "pitch5", "yaw20", "step10", "yaw20-step10", "headset-fov", "headset-fov-yaw20", "off-again"})
    all(name);

  {
    // The default field of view (headset): yaw 20 against pose 0, both drawn with the headset's FOV.
    const Picture& a = pics["headset-fov"];
    const Picture& b = pics["headset-fov-yaw20"];
    double c_x, c_y;
    const int pr_x = ProfileShift(a, b, false, static_cast<int>(W * 3 / 4), &c_x);
    const int pr_y = ProfileShift(a, b, true, static_cast<int>(H * 3 / 4), &c_y);
    Log("immtest headset-fov vs headset-fov-yaw20: edge profile shift x %+d px (corr %.2f) y %+d px (corr %.2f)",
        pr_x, c_x, pr_y, c_y);
  }

  if (ExactDiffPixels(off, pics["pose0"], 0, 0, W, H) != 0)
  {
    Log("immtest FAIL: pose 0 does not match the normal picture");
    ok = false;
  }
  if (ExactDiffPixels(off, pics["off-again"], 0, 0, W, H) != 0)
  {
    Log("immtest FAIL: off after on does not match off");
    ok = false;
  }
  if (!(flags["yaw20"] & RETRO_VIDEO_VIEWS_FLAG_TRACKED) || (flags["off"] & RETRO_VIDEO_VIEWS_FLAG_TRACKED))
  {
    Log("immtest note: tracked flag yaw20 %u, off %u", flags["yaw20"], flags["off"]);
  }
  s.options["psxr_ps1_immersive"] = "disabled";
  s.options_changed = true;
  return ok;
}

// PS1 Geometry 3D and Immersive together (integration): the same game frame (state reloaded) in every combination.
//  mono         stereo off, Immersive off: the reference picture
//  stereo       Geometry 3D only (screen mode: 3D Depth, convergence probe)
//  imm*         Immersive only (game field of view): pose 0, yaw 20, the head half an IPD left/right (IPD 0)
//  both*        both: IPD 0 (must be mono in both eyes), 64 mm, yaw 20, and with the headset's field of view
//  off-again    both off again: must be mono
// Each eye of a side-by-side picture is compared on its own. The hud= rectangle (2D) must be the same in every eye of
// every variant. Fails on: pose 0 / IPD 0 not the mono picture, off-again not mono, a 2D game (no immersive_ok)
// changing at all, eyes the same where they should differ, missing tracked flag or poses.
Picture EyeOf(const Picture& p, unsigned eye, unsigned eye_w)
{
  Picture out;
  out.w = eye_w;
  out.h = p.h;
  out.rgba.resize(static_cast<size_t>(eye_w) * p.h * 4);
  for (unsigned y = 0; y < p.h; y++)
    std::memcpy(&out.rgba[static_cast<size_t>(y) * eye_w * 4], &p.rgba[(static_cast<size_t>(y) * p.w + eye * eye_w) * 4],
                static_cast<size_t>(eye_w) * 4);
  return out;
}

bool ComboTest(const std::string& prefix)
{
  Session& s = *s_session;
  std::vector<uint8_t> state(s.core.retro_serialize_size());
  if (state.empty() || !s.core.retro_serialize(state.data(), state.size()))
  {
    Log("combotest: serialize failed");
    return false;
  }
  s.vr_status = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO | RETRO_VIDEO_VIEWS_STATUS_HMD;
  const bool game_3d = s.readback["psxr_ps1_immersive_ok"] == "true";
  Log("combotest: psxr_ps1_immersive_ok = %s, psxr_ps1_has_3d = %s", s.readback["psxr_ps1_immersive_ok"].c_str(),
      s.readback["psxr_ps1_has_3d"].c_str());

  struct Variant
  {
    const char* name;
    const char* stereo;
    const char* immersive;
    const char* fov;
    Pose pose;
    const char* separation = "100";
    const char* depth = "disabled";
  };
  Pose p0;
  Pose ipd0;
  ipd0.ipd = 0.0f;
  Pose yaw20;
  yaw20.yaw_deg = 20.0f;
  Pose left = ipd0, right = ipd0;
  left.x_m = -0.032f;
  right.x_m = 0.032f;
  // Order matters: the core takes its origin from the head when Immersive is switched on (here: pose 0).
  const Variant variants[] = {
    {"mono", "disabled", "disabled", "game", p0},
    {"mono-depth", "disabled", "disabled", "game", p0, "100", "enabled"}, // PGXP depth buffer on, as stereo has it
    {"stereo", "geometry", "disabled", "game", p0},
    {"stereo-sep0", "geometry", "disabled", "game", p0, "0"},
    {"imm", "disabled", "enabled", "game", p0},
    {"imm-yaw20", "disabled", "enabled", "game", yaw20},
    {"imm-left", "disabled", "enabled", "game", left},
    {"imm-right", "disabled", "enabled", "game", right},
    {"both-ipd0", "geometry", "enabled", "game", ipd0},
    {"both", "geometry", "enabled", "game", p0},
    {"both-yaw20", "geometry", "enabled", "game", yaw20},
    {"both-imm-off", "geometry", "disabled", "game", p0}, // Immersive off under Geometry 3D: halves, not tracked
    {"imm-hs", "disabled", "enabled", "headset", p0},
    {"imm-hs-left", "disabled", "enabled", "headset", left},
    {"imm-hs-right", "disabled", "enabled", "headset", right},
    {"both-hs", "geometry", "enabled", "headset", p0},
    {"both-hs-yaw20", "geometry", "enabled", "headset", yaw20},
    {"off-again", "disabled", "disabled", "game", p0},
  };
  struct Result
  {
    Picture pic;
    bool sbs = false;
    unsigned views = 0, flags = 0;
    bool poses = false;
    retro_vr_frame_state fs = {};
  };
  std::map<std::string, Result> res;
  for (const Variant& v : variants)
  {
    const std::pair<const char*, const char*> opts[] = {
      {"psxr_ps1_stereo", v.stereo}, {"psxr_ps1_immersive", v.immersive}, {"psxr_ps1_immersive_fov", v.fov},
      {"psxr_ps1_stereo_separation", v.separation}, {"psxr_depth", v.depth}};
    for (const auto& [k, val] : opts)
    {
      if (s.options[k] != val)
      {
        s.options[k] = val;
        s.options_changed = true;
      }
    }
    s.pose = v.pose;
    s.have_poses = false;
    if (!s.core.retro_unserialize(state.data(), state.size()))
      Log("combotest: unserialize failed before %s", v.name);
    RunFrames(12);
    Result& r = res[v.name];
    if (!Grab(&r.pic, prefix + "-" + v.name + ".png"))
      return false;
    r.views = static_cast<unsigned>(s.views.size());
    r.flags = s.views_flags;
    r.sbs = (s.views.size() == 2 && s.views[1].x != 0);
    r.poses = s.have_poses && s.poses_frame + 1 >= s.frame;
    r.fs = s.poses;
    std::string vdesc;
    for (const auto& vw : s.views)
    {
      char buf[64];
      std::snprintf(buf, sizeof(buf), " [eye %u %u,%u %ux%u]", vw.eye, vw.x, vw.y, vw.width, vw.height);
      vdesc += buf;
    }
    Log("combotest %s: frame %ux%u, %u views%s, flags %u (tracked %s), poses %s", v.name, r.pic.w, r.pic.h, r.views,
        vdesc.c_str(), r.flags, (r.flags & RETRO_VIDEO_VIEWS_FLAG_TRACKED) ? "yes" : "no", r.poses ? "sent" : "none");
    if (r.poses)
      Log("combotest %s: poses eyes x %.4f %.4f m, fov tan %.3f %.3f %.3f %.3f", v.name, r.fs.eyes[0].position[0],
          r.fs.eyes[1].position[0], r.fs.eyes[0].fov_tan[0], r.fs.eyes[0].fov_tan[1], r.fs.eyes[0].fov_tan[2],
          r.fs.eyes[0].fov_tan[3]);
  }

  const Picture& mono = res["mono"].pic;
  const unsigned W = mono.w, H = mono.h;
  bool ok = true;
  auto fail = [&](const char* what, const char* name) {
    Log("combotest FAIL: %s (%s)", what, name);
    ok = false;
  };
  // Eye `e` of a variant (the whole picture for a flat one).
  auto eye = [&](const char* name, unsigned e) -> Picture {
    const Result& r = res[name];
    if (r.pic.w == 2 * W)
      return EyeOf(r.pic, e, W);
    return r.pic;
  };
  auto exact = [&](const Picture& a, const Picture& b) {
    return (a.w == b.w && a.h == b.h) ? ExactDiffPixels(a, b, 0, 0, a.w, a.h) : static_cast<size_t>(a.w) * a.h;
  };
  auto describe = [&](const char* what, const Picture& a, const Picture& b) {
    if (a.w != b.w || a.h != b.h)
    {
      Log("combotest %s: sizes differ", what);
      return;
    }
    const size_t n = exact(a, b);
    const Diff d = Compare(a, 0, 0, b, 0, 0, a.w, a.h);
    double e_top, e_bottom, c_x;
    const int sh_top = BestShift(a, b, a.h / 8, a.h * 3 / 8, 48, &e_top);
    const int sh_bottom = BestShift(a, b, a.h * 5 / 8, a.h * 7 / 8, 48, &e_bottom);
    const int pr_x = ProfileShift(a, b, false, static_cast<int>(a.w * 3 / 4), &c_x);
    Log("combotest %s: %zu pixels differ (%.2f%%), mean abs diff %.2f, %.1f%% by >8; shift top band %+d px (err %.1f), "
        "bottom band %+d px (err %.1f); edge profile x %+d px (corr %.2f)",
        what, n, 100.0 * n / (double(a.w) * a.h), d.mad, d.changed_percent, sh_top, e_top, sh_bottom, e_bottom, pr_x,
        c_x);
  };
  auto hud = [&](const char* name, const Picture& p) -> size_t {
    if (!s.spec->hud[2] || !s.spec->hud[3] || p.w != W)
      return 0;
    return ExactDiffPixels(mono, p, s.spec->hud[0], s.spec->hud[1], s.spec->hud[2], s.spec->hud[3]);
  };

  for (const Variant& v : variants)
  {
    const Result& r = res[v.name];
    if (r.pic.h != H || (r.pic.w != W && r.pic.w != 2 * W))
    {
      fail("unexpected frame size", v.name);
      continue;
    }
    for (unsigned e = 0; e < (r.pic.w == 2 * W ? 2u : 1u); e++)
    {
      char what[96];
      std::snprintf(what, sizeof(what), "mono vs %s%s", v.name, r.pic.w == W ? "" : (e ? " right" : " left"));
      const Picture p = eye(v.name, e);
      describe(what, mono, p);
      if (s.spec->hud[2])
      {
        const size_t h = hud(v.name, p);
        Log("combotest %s: HUD %u,%u %ux%u: %zu pixels differ from mono", what, s.spec->hud[0], s.spec->hud[1],
            s.spec->hud[2], s.spec->hud[3], h);
        // Only a real 2D piece has to stay (Crash's titles and icons go through the GTE: 3D, they move).
        if (h && s.spec->hud_2d)
          fail("2D (hud=) moved", what);
      }
      if (!game_3d && exact(mono, p) != 0)
        fail("a 2D game's picture changed", what);
    }
    const bool tracked = (r.flags & RETRO_VIDEO_VIEWS_FLAG_TRACKED) != 0;
    const bool want_tracked = game_3d && std::strcmp(v.immersive, "enabled") == 0;
    if (tracked != want_tracked)
      fail(want_tracked ? "not tracked" : "tracked", v.name);
    if (tracked && !s.spec->refuse_poses && !r.poses)
      fail("tracked frame without poses", v.name);
    const bool want_views = want_tracked || (std::strcmp(v.stereo, "geometry") == 0);
    if ((r.views == 2) != want_views || (r.sbs != (std::strcmp(v.stereo, "geometry") == 0) && r.views == 2))
      fail("views", v.name);
  }

  // Stereo pairs: the eyes against each other.
  for (const char* name : {"stereo", "both-ipd0", "both", "both-yaw20", "both-hs", "both-hs-yaw20"})
  {
    char what[64];
    std::snprintf(what, sizeof(what), "%s left vs right", name);
    describe(what, eye(name, 0), eye(name, 1));
  }
  if (exact(mono, res["off-again"].pic) != 0)
    fail("off again isn't mono", "off-again");
  if (game_3d)
  {
    // Pose 0 and IPD 0 with both on: the mono picture in each eye.
    if (exact(mono, res["imm"].pic) != 0)
      fail("Immersive pose 0 isn't mono", "imm");
    // Both on, pose 0, IPD 0: the separation-0 stereo picture in each eye, and that against mono with the PGXP
    // depth buffer on (Geometry 3D turns it on; it changes a few depth-tested pixels against plain mono).
    if (exact(eye("stereo-sep0", 0), eye("both-ipd0", 0)) != 0 || exact(eye("stereo-sep0", 1), eye("both-ipd0", 1)) != 0)
      fail("both, pose 0, IPD 0 isn't the separation 0 stereo picture in each eye", "both-ipd0");
    describe("mono-depth vs both-ipd0 left", res["mono-depth"].pic, eye("both-ipd0", 0));
    if (exact(res["mono-depth"].pic, eye("both-ipd0", 0)) != 0 || exact(res["mono-depth"].pic, eye("both-ipd0", 1)) != 0)
      fail("both, pose 0, IPD 0 isn't mono (depth buffer on) in each eye", "both-ipd0");
    if (exact(eye("both-ipd0", 0), eye("both-ipd0", 1)) != 0)
      fail("both, pose 0, IPD 0: the eyes differ", "both-ipd0");
    if (exact(eye("both", 0), eye("both", 1)) == 0)
      fail("both: the eyes are the same", "both");
    // Each eye of the pair against the head camera moved there (the GTE's own maths): the mapping.
    describe("both left vs imm-left", eye("both", 0), res["imm-left"].pic);
    describe("both right vs imm-right", eye("both", 1), res["imm-right"].pic);
    describe("both left vs imm (centre)", eye("both", 0), res["imm"].pic);
    describe("both-hs left vs imm-hs-left", eye("both-hs", 0), res["imm-hs-left"].pic);
    describe("both-hs right vs imm-hs-right", eye("both-hs", 1), res["imm-hs-right"].pic);
    describe("both-hs left vs imm-hs (centre)", eye("both-hs", 0), res["imm-hs"].pic);
    // The head turned: the scene turns in both eyes, like Immersive alone.
    describe("both left vs both-yaw20 left", eye("both", 0), eye("both-yaw20", 0));
    describe("both right vs both-yaw20 right", eye("both", 1), eye("both-yaw20", 1));
    describe("imm vs imm-yaw20", res["imm"].pic, res["imm-yaw20"].pic);
    describe("both-hs left vs both-hs-yaw20 left", eye("both-hs", 0), eye("both-hs-yaw20", 0));
    // Poses: stereo pictures carry each eye's position, IPD apart.
    const Result& b = res["both"];
    if (b.poses && std::abs((b.fs.eyes[1].position[0] - b.fs.eyes[0].position[0]) - 0.064f) > 1e-4f)
      fail("both: poses aren't the eyes'", "both");
    const Result& m = res["imm"];
    if (m.poses && std::abs(m.fs.eyes[1].position[0] - m.fs.eyes[0].position[0]) > 1e-6f)
      fail("imm: one picture, the poses should be the head's centre", "imm");
  }
  Log("combotest: %s (view poses calls %u)", ok ? "all checks passed" : "FAILED", s.poses_calls);
  s.options["psxr_ps1_immersive"] = "disabled";
  s.options["psxr_ps1_stereo"] = "disabled";
  s.options_changed = true;
  return ok;
}

// variant=NAME:key=value,...: the state after the run's frames, loaded again for each variant and run on vframes=
// frames with its options and head pose; the picture goes to <png>-NAME.png. The same game frame every time, so two
// variants differ only by what was set. A variant's options hold for it alone. The head is at the origin when the state
// loads (the core takes its origin then) and at the variant's pose from the second frame on.
bool VariantRuns()
{
  Session& s = *s_session;
  std::vector<uint8_t> state(s.core.retro_serialize_size());
  if (state.empty() || !s.core.retro_serialize(state.data(), state.size()))
  {
    Log("variants: serialize failed");
    return false;
  }
  const std::map<std::string, std::string> options = s.options;
  const std::string base = s.spec->png.substr(0, s.spec->png.size() - 4);
  for (const RunSpec::Variant& v : s.spec->variants)
  {
    s.options = options;
    Pose pose;
    for (const auto& [k, value] : v.set)
    {
      const float f = static_cast<float>(std::atof(value.c_str()));
      if (k == "yaw")
        pose.yaw_deg = f;
      else if (k == "pitch")
        pose.pitch_deg = f;
      else if (k == "ipd")
        pose.ipd = f;
      else if (k == "x")
        pose.x_m = f;
      else if (k == "z")
        pose.z_m = f;
      else
        s.options[k] = value;
    }
    s.options_changed = true;
    s.pose = Pose{};
    if (!s.core.retro_unserialize(state.data(), state.size()))
      return false;
    RunFrames(1);
    s.pose = pose;
    RunFrames(s.spec->variant_frames);
    Picture pic;
    if (!Grab(&pic, base + "-" + v.name + ".png"))
      return false;
    Log("variant %s: %ux%u, %zu views, flags %u", v.name.c_str(), pic.w, pic.h, s.views.size(), s.views_flags);
  }
  s.options = options;
  s.options_changed = true;
  s.pose = Pose{};
  return true;
}

bool RunCore(const RunSpec& spec)
{
  Session session;
  session.spec = &spec;
  session.options = spec.options;
  session.vr_status = spec.vr_status;
  s_session = &session;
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

  retro_game_info game = {};
  game.path = spec.game.c_str();
  bool ok = c.retro_load_game(&game);
  if (!ok)
    Log("retro_load_game failed");
  if (ok && (!session.hw_requested || !SetupHWContext()))
  {
    Log("HW context setup failed");
    ok = false;
  }

  bool image_ok = false;
  if (ok)
  {
    retro_system_av_info av = {};
    c.retro_get_system_av_info(&av);
    Log("av: %ux%u (max %ux%u) aspect %.3f, %.3f fps, %.0f Hz", av.geometry.base_width, av.geometry.base_height,
        av.geometry.max_width, av.geometry.max_height, av.geometry.aspect_ratio, av.timing.fps, av.timing.sample_rate);

    if (!spec.load_state.empty())
    {
      // ARMSX2 boots on its own thread: retro_serialize_size() stays 0 until the VM is up, and unserialize fails
      // before that. Run frames until it is (up to ~20 s of host frames), then load.
      RunFrames(2);
      for (unsigned tries = 0; tries < 2000 && c.retro_serialize_size() == 0; tries++)
      {
        RunFrames(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      if (!LoadState(spec.load_state))
        ok = false;
    }

    // Disc control: what the core says about its discs.
    const auto disc_report = [&](const char* when) {
      if (!session.disk.get_num_images)
      {
        Log("DISCS %s: no disc control", when);
        return;
      }
      std::string labels;
      for (unsigned d = 0; d < session.disk.get_num_images(); d++)
      {
        char label[256] = {};
        if (session.disk.get_image_label && session.disk.get_image_label(d, label, sizeof(label)))
          labels += std::string(d ? ", \"" : "\"") + label + "\"";
      }
      Log("DISCS %s (%s): %u, disc %u in, tray %s; labels %s", when, session.disk_api, session.disk.get_num_images(),
          session.disk.get_image_index() + 1, session.disk.get_eject_state() ? "open" : "shut",
          labels.empty() ? "-" : labels.c_str());
    };
    disc_report("at start");

    const auto frame_time = std::chrono::duration<double>(1.0 / (av.timing.fps > 1.0 ? av.timing.fps : 60.0));
    auto next = std::chrono::steady_clock::now();
    const auto run_start = next;
    const unsigned presented_start = session.frames_presented;
    auto window_start = run_start;
    unsigned window_presented = presented_start;
    const auto elapsed = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - run_start).count(); };
    for (unsigned i = 0; i < spec.frames && (spec.seconds <= 0.0 || elapsed() < spec.seconds); i++)
    {
      if (spec.pace)
      {
        next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(frame_time);
        std::this_thread::sleep_until(next);
      }
      for (auto [it, end] = spec.cheats_at.equal_range(session.frame); it != end; ++it)
      {
        if (!session.core.retro_cheat_set || !session.core.retro_cheat_reset)
        {
          Log("frame %u: CHEAT the core has no retro_cheat_set", session.frame);
          ok = false;
        }
        else if (it->second == "reset")
        {
          session.core.retro_cheat_reset();
          session.cheat_index = 0;
          Log("frame %u: cheats reset", session.frame);
        }
        else
        {
          Log("frame %u: cheat %u = %s", session.frame, session.cheat_index, it->second.c_str());
          session.core.retro_cheat_set(session.cheat_index++, true, it->second.c_str());
        }
      }
      for (auto [it, end] = spec.options_at.equal_range(session.frame); it != end; ++it)
      {
        Log("frame %u: option %s = %s (live)", session.frame, it->second.first.c_str(), it->second.second.c_str());
        session.options[it->second.first] = it->second.second;
        session.options_changed = true;
      }
      for (const RunSpec::DiscChange& dc : spec.discs)
      {
        if (!session.disk.set_eject_state)
          break;
        if (session.frame == dc.frame)
        {
          const bool opened = session.disk.set_eject_state(true);
          const bool chose = session.disk.set_image_index(dc.index);
          Log("frame %u: DISC tray open %s, disc %u chosen %s", session.frame, opened ? "ok" : "FAILED", dc.index + 1,
              chose ? "ok" : "FAILED");
          if (!opened || !chose)
            ok = false;
        }
        if (session.frame == dc.frame + dc.hold)
        {
          const bool shut = session.disk.set_eject_state(false);
          Log("frame %u: DISC tray shut %s, disc %u in", session.frame, shut ? "ok" : "FAILED",
              session.disk.get_image_index() + 1);
          if (!shut || session.disk.get_image_index() != dc.index)
            ok = false;
        }
      }
      const unsigned presented_before = session.frames_presented;
      c.retro_run();
      for (const RunSpec::Peek& pk : spec.peeks)
      {
        if (pk.frame != session.frame)
          continue;
        const uint8_t* ram =
          c.retro_get_memory_data ? static_cast<const uint8_t*>(c.retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM)) : nullptr;
        const size_t ram_size = c.retro_get_memory_size ? c.retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM) : 0;
        // An offset into what the core exposes; past it, a PS1 address (KSEG0/KSEG1 mirrors of the 2 MB).
        const unsigned at = pk.address < ram_size ? pk.address : (pk.address & 0x1FFFFFu);
        if (!ram || at + 1 >= ram_size)
        {
          Log("frame %u: PEEK no system RAM from the core", session.frame);
          ok = false;
          continue;
        }
        const unsigned v = ram[at] | (ram[at + 1] << 8);
        Log("frame %u: PEEK %08x = %04x (want %04x): %s", session.frame, pk.address, v, pk.value,
            v == pk.value ? "ok" : "FAILED");
        if (v != pk.value)
          ok = false;
      }
      session.frame++;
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
          window_start = now;
          window_presented = session.frames_presented;
        }
      }
      if (!spec.state.empty() && session.frame == spec.state_at)
        SaveState(spec.state);
      if (spec.shots && session.frame % spec.shots == 0 && !spec.png.empty())
      {
        Picture shot;
        Grab(&shot, spec.png.substr(0, spec.png.size() - 4) + "-" + std::to_string(session.frame) + ".png");
      }
      else if (spec.layer_check && session.frame % spec.layer_check == 0 && session.have_layers &&
               session.layers_frame + 1 == session.frame)
      {
        Picture shot;
        if (ReadbackLastImage(&shot.rgba, &shot.w, &shot.h))
          CheckLayers(shot, std::string());
      }
      if (i == 0)
      {
        SignalSnapshot now;
        now.Take();
        DiffSignals("after load + first frame", sig_before, now);
      }
    }

    Log("frames run %u, presented %u, duped %u, audio frames %zu", session.frame, session.frames_presented,
        session.frames_duped, session.audio_frames);
    disc_report("at end");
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

    Picture pic;
    if (Grab(&pic, spec.png))
      image_ok = pic.lit_percent > 1.0;

    if (!spec.variants.empty())
      image_ok &= VariantRuns();
    if (!spec.vrtest.empty())
      image_ok &= VRTest(spec.vrtest);
    if (!spec.immtest.empty())
      image_ok &= ImmersiveTest(spec.immtest);
    if (!spec.combotest.empty())
      image_ok &= ComboTest(spec.combotest);
    if (session.layers_calls)
    {
      std::string hist;
      for (const auto& [count, frames] : session.layers_count_hist)
        hist += " " + std::to_string(count) + " layers: " + std::to_string(frames);
      Log("LAYERS SUMMARY: %u calls,%s; %u checks, %u with errors (%zu pixels in two layers, %zu in none, %zu not "
          "the frame's colour); %.4f%% of what stood still changed layer, over 0.5%% of it in %u checks",
          session.layers_calls, hist.c_str(), session.checks, session.checks_bad, session.check_overlap,
          session.check_uncovered, session.check_mismatch,
          session.check_same ? 100.0 * session.check_jumped / session.check_same : 0.0, session.checks_jump);
    }
  }

  ContextDestroy();
  c.retro_unload_game();
  DestroyHWContext();
  c.retro_deinit();
  if (session.vr_status_calls || session.views_calls)
  {
    Log("VR calls: status %u, set_views %u, frame_state %u, head_pose %u, view_poses %u%s", session.vr_status_calls,
        session.views_calls, session.vr_frame_state_calls, session.vr_head_pose_calls, session.poses_calls,
        spec.refuse_poses ? " (refused)" : "");
    const unsigned* a = session.pose_age;
    Log("shown pose age in runs: 0:%u 1:%u 2:%u 3:%u 4:%u 5:%u 6:%u 7+:%u", a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
  }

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
    std::lock_guard lock(s_vk.queue_mutex);
    if (s_vk.device)
      s_vk.DeviceWaitIdle(s_vk.device);
  }

  const bool pass = ok && image_ok && session.device_mismatches == 0;
  Log("result: %s (device mismatches %u, destroy_device calls %u, vvl errors so far %u)", pass ? "PASS" : "FAIL",
      session.device_mismatches, session.destroy_device_calls, s_validation_errors[s_tag]);
  s_tag = "host";
  s_session = nullptr;
  return pass;
}

//////////////////////////////////////////////////////////////////////////
// Command line
//////////////////////////////////////////////////////////////////////////

unsigned ButtonMask(const std::string& list)
{
  static const std::map<std::string, unsigned> ids = {
    {"b", RETRO_DEVICE_ID_JOYPAD_B},         {"y", RETRO_DEVICE_ID_JOYPAD_Y},
    {"select", RETRO_DEVICE_ID_JOYPAD_SELECT}, {"start", RETRO_DEVICE_ID_JOYPAD_START},
    {"up", RETRO_DEVICE_ID_JOYPAD_UP},       {"down", RETRO_DEVICE_ID_JOYPAD_DOWN},
    {"left", RETRO_DEVICE_ID_JOYPAD_LEFT},   {"right", RETRO_DEVICE_ID_JOYPAD_RIGHT},
    {"a", RETRO_DEVICE_ID_JOYPAD_A},         {"x", RETRO_DEVICE_ID_JOYPAD_X},
    {"l", RETRO_DEVICE_ID_JOYPAD_L},         {"r", RETRO_DEVICE_ID_JOYPAD_R},
  };
  unsigned mask = 0;
  size_t pos = 0;
  while (pos <= list.size())
  {
    const size_t end = list.find('+', pos);
    const std::string name = list.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    auto it = ids.find(name);
    if (it != ids.end())
      mask |= 1u << it->second;
    else
      Log("unknown button '%s'", name.c_str());
    if (end == std::string::npos)
      break;
    pos = end + 1;
  }
  return mask;
}

std::vector<std::string> Split(const std::string& s, char sep)
{
  std::vector<std::string> out;
  size_t pos = 0;
  while (true)
  {
    const size_t end = s.find(sep, pos);
    out.push_back(s.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
    if (end == std::string::npos)
      break;
    pos = end + 1;
  }
  return out;
}

bool ParseRunArg(RunSpec& spec, const std::string& arg)
{
  const size_t eq = arg.find('=');
  if (eq == std::string::npos)
    return false;
  const std::string key = arg.substr(0, eq);
  const std::string value = arg.substr(eq + 1);
  if (key == "core")
    spec.core = value;
  else if (key == "game")
    spec.game = value;
  else if (key == "frames")
    spec.frames = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "png")
    spec.png = value;
  else if (key == "vrtest")
    spec.vrtest = value;
  else if (key == "immtest")
    spec.immtest = value;
  else if (key == "combotest")
    spec.combotest = value;
  else if (key == "hud2d")
    spec.hud_2d = (value == "1");
  else if (key == "poses")
    spec.refuse_poses = (value == "refuse");
  else if (key == "layers")
    spec.refuse_layers = (value == "refuse");
  else if (key == "layercheck")
    spec.layer_check = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "hud")
  {
    const auto f = Split(value, ':');
    if (f.size() != 4)
      return false;
    for (int i = 0; i < 4; i++)
      spec.hud[i] = static_cast<unsigned>(std::stoul(f[i]));
  }
  else if (key == "state")
    spec.state = value;
  else if (key == "state_at")
    spec.state_at = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "load_state")
    spec.load_state = value;
  else if (key == "pace")
    spec.pace = value == "1";
  else if (key == "seconds")
  {
    spec.seconds = std::strtod(value.c_str(), nullptr);
    if (spec.seconds > 0.0 && spec.frames == 300)
      spec.frames = UINT_MAX;
  }
  else if (key == "idle_us")
    spec.idle_us = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "shots")
    spec.shots = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "opt")
  {
    const size_t eq2 = value.find('=');
    if (eq2 == std::string::npos)
      return false;
    spec.options[value.substr(0, eq2)] = value.substr(eq2 + 1);
  }
  else if (key == "disc") // FRAME:INDEX[:HOLD], disc index from 0
  {
    const auto f = Split(value, ':');
    if (f.size() < 2)
      return false;
    spec.discs.push_back({static_cast<unsigned>(std::strtoul(f[0].c_str(), nullptr, 10)),
                          static_cast<unsigned>(std::strtoul(f[1].c_str(), nullptr, 10)),
                          f.size() > 2 ? static_cast<unsigned>(std::strtoul(f[2].c_str(), nullptr, 10)) : 60u});
  }
  else if (key == "discapi")
    spec.disc_plain = (value == "plain");
  else if (key == "cheat") // FRAME:CODE (a code as libretro sends it, "80012345 0001+..."), or FRAME:reset
  {
    const size_t colon = value.find(':');
    if (colon == std::string::npos)
      return false;
    spec.cheats_at.emplace(static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10)), value.substr(colon + 1));
  }
  else if (key == "peek") // FRAME:ADDR:VALUE16, hex address and value (system RAM, little-endian)
  {
    const auto f = Split(value, ':');
    if (f.size() != 3)
      return false;
    spec.peeks.push_back({static_cast<unsigned>(std::strtoul(f[0].c_str(), nullptr, 10)),
                          static_cast<unsigned>(std::strtoul(f[1].c_str(), nullptr, 16)),
                          static_cast<unsigned>(std::strtoul(f[2].c_str(), nullptr, 16))});
  }
  else if (key == "opt_at") // FRAME:key=value, a live option change before that frame's retro_run
  {
    const size_t colon = value.find(':');
    const size_t eq2 = value.find('=');
    if (colon == std::string::npos || eq2 == std::string::npos || eq2 < colon)
      return false;
    spec.options_at.emplace(static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10)),
                            std::make_pair(value.substr(colon + 1, eq2 - colon - 1), value.substr(eq2 + 1)));
  }
  else if (key == "vframes")
    spec.variant_frames = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "variant") // NAME:key=value,key=value
  {
    const size_t colon = value.find(':');
    RunSpec::Variant v;
    v.name = value.substr(0, colon);
    if (colon != std::string::npos)
    {
      for (const std::string& pair : Split(value.substr(colon + 1), ','))
      {
        const size_t eq2 = pair.find('=');
        if (eq2 == std::string::npos)
          return false;
        v.set.emplace_back(pair.substr(0, eq2), pair.substr(eq2 + 1));
      }
    }
    spec.variants.push_back(std::move(v));
  }
  else if (key == "press") // FRAME:LEN:buttons
  {
    const auto f = Split(value, ':');
    if (f.size() != 3)
      return false;
    const unsigned from = static_cast<unsigned>(std::stoul(f[0]));
    const unsigned len = static_cast<unsigned>(std::stoul(f[1]));
    spec.presses.push_back({from, from + len - 1, len, len, ButtonMask(f[2])});
  }
  else if (key == "mash") // FROM:TO:PERIOD:buttons, held 4 frames each time
  {
    const auto f = Split(value, ':');
    if (f.size() != 4)
      return false;
    spec.presses.push_back({static_cast<unsigned>(std::stoul(f[0])), static_cast<unsigned>(std::stoul(f[1])),
                            static_cast<unsigned>(std::stoul(f[2])), 4, ButtonMask(f[3])});
  }
  else if (key == "vr")
  {
    const unsigned stereo = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO;
    spec.vr_status = value == "hmd" ? (stereo | RETRO_VIDEO_VIEWS_STATUS_HMD) : value == "stereo" ? stereo : 0;
  }
  else
    return false;
  return true;
}

} // namespace

int main(int argc, char* argv[])
{
  std::vector<RunSpec> runs;

  if (argc >= 7 && argv[1][0] != '-')
  {
    // Old form: one core, PSXR_TEST_OPTIONS="key=value,key=value".
    RunSpec spec;
    spec.core = argv[1];
    spec.game = argv[2];
    s_opt.system_dir = argv[3];
    s_opt.save_dir = argv[4];
    spec.frames = static_cast<unsigned>(std::strtoul(argv[5], nullptr, 10));
    spec.png = argv[6];
    if (const char* opts = std::getenv("PSXR_TEST_OPTIONS"))
    {
      for (const std::string& kv : Split(opts, ','))
      {
        const size_t eq = kv.find('=');
        if (eq != std::string::npos)
          spec.options[kv.substr(0, eq)] = kv.substr(eq + 1);
      }
    }
    runs.push_back(spec);
  }
  else
  {
    for (int i = 1; i < argc; i++)
    {
      const std::string a = argv[i];
      if (a == "--sys" && i + 1 < argc)
        s_opt.system_dir = argv[++i];
      else if (a == "--save" && i + 1 < argc)
        s_opt.save_dir = argv[++i];
      else if (a == "--validate")
        s_opt.validate = true;
      else if (a == "--probe")
        s_opt.probe = true;
      else if (a == "--keep-loaded")
        s_opt.keep_loaded = true;
      else if (a == "--no-restore-signals")
        s_opt.restore_signals = false;
      else if (a == "--run")
        runs.emplace_back();
      else if (!runs.empty() && ParseRunArg(runs.back(), a))
        continue;
      else
      {
        std::fprintf(stderr, "bad argument: %s\n", a.c_str());
        return 2;
      }
    }
  }
  if (runs.empty() || s_opt.system_dir.empty() || s_opt.save_dir.empty())
  {
    std::fprintf(stderr, "usage: %s [--sys DIR --save DIR --validate --probe --keep-loaded --no-restore-signals] "
                         "--run core=... game=... frames=N png=... [opt=k=v] [press=F:L:btns] [mash=A:B:P:btns] "
                         "[vr=off|stereo|hmd] [vrtest=PREFIX] ...\n",
                 argv[0]);
    return 2;
  }

  if (!LoadVulkan() || !CreateInstance())
    return 1;
  if (!s_opt.probe && !CreateSharedDevice())
    return 1;

  unsigned passed = 0;
  std::vector<std::string> results;
  for (const RunSpec& spec : runs)
  {
    const bool ok = RunCore(spec);
    passed += ok ? 1 : 0;
    results.push_back(std::string(ok ? "PASS " : "FAIL ") + spec.core);
  }

  if (s_vk.device && s_vk.device_is_shared)
  {
    s_vk.DeviceWaitIdle(s_vk.device);
    Log("destroying the shared device (validation reports objects cores left on it)");
    s_tag = "teardown";
    s_vk.DestroyDevice(s_vk.device, nullptr);
    s_tag = "host";
  }
  if (s_vk.messenger)
    s_vk.DestroyDebugUtilsMessengerEXT(s_vk.instance, s_vk.messenger, nullptr);
  s_vk.DestroyInstance(s_vk.instance, nullptr);

  for (const std::string& r : results)
    Log("%s", r.c_str());
  for (auto& [tag, n] : s_validation_errors)
    Log("validation errors from %s: %u", tag.c_str(), n);
  for (auto& [tag, n] : s_validation_warnings)
    Log("validation warnings from %s: %u", tag.c_str(), n);
  Log("%u/%zu runs passed", passed, runs.size());
  return passed == runs.size() ? 0 : 1;
}
