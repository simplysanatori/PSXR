// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR vr-core: copied from worktrees/duckstation src/psxr-libretro/test_host (8ede0a870); becomes psxr-vrhost.
// PSXR: split from src/vr/host/libretro_test_host.cpp

// The frontend's Vulkan side: the instance, the shared device made first with the union of what the cores ask for,
// the checks of each core's request against it, and the proc-addr interception handed to cores (vkCreateDevice,
// vkDestroyDevice/Instance, the queue lock around submits and waits). See libretro_frontend.h.

#include "adapter_internal.h"
#include "vr/foveation/foveation_state.h" // PSXR foveation
#include "vr/dynamic_res.h"                // PSXR next-rows: Dynamic Resolution
#include "vr/dynamic_res_timer.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

namespace PSXR::Libretro {

FrontendOptions s_opt;
VR::Runtime* s_xr = nullptr;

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
#ifdef __ANDROID__
  constexpr const char* kLoader = "libvulkan.so"; // PSXR android: no versioned name there
#else
  constexpr const char* kLoader = "libvulkan.so.1";
#endif
  vk.loader = dlopen(kLoader, RTLD_NOW | RTLD_LOCAL);
  if (!vk.loader)
  {
    Log("dlopen(%s) failed: %s", kLoader, dlerror());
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
  vk.api_version = std::min<uint32_t>(loader_version & 0xFFFFF000u, s_opt.max_api);
  if (s_xr)
    vk.api_version = std::min<uint32_t>(vk.api_version, s_xr->Vulkan()->MaxApiVersion()); // SteamVR, xrmock: 1.2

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
  // PSXR qt-cores: the host's own (a window's surface), where the loader has them.
  if (!s_opt.instance_extensions.empty())
  {
    auto enumerate = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
      vk.GetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties"));
    uint32_t count = 0;
    std::vector<VkExtensionProperties> have;
    if (enumerate && enumerate(nullptr, &count, nullptr) == VK_SUCCESS)
    {
      have.resize(count);
      enumerate(nullptr, &count, have.data());
    }
    for (const std::string& want : s_opt.instance_extensions)
    {
      const bool there = std::any_of(have.begin(), have.end(),
                                     [&](const VkExtensionProperties& p) { return want == p.extensionName; });
      const bool listed = std::any_of(extensions.begin(), extensions.end(),
                                      [&](const char* e) { return want == e; });
      if (there && !listed)
        extensions.push_back(want.c_str());
      else if (!there)
        Log("instance extension %s not available here, left out", want.c_str());
    }
  }

  VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ici.pApplicationInfo = &app;
  ici.enabledLayerCount = static_cast<uint32_t>(layers.size());
  ici.ppEnabledLayerNames = layers.data();
  ici.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
  ici.ppEnabledExtensionNames = extensions.data();
  VkResult res = VK_SUCCESS;
  if (s_xr)
  {
    vk.instance = s_xr->Vulkan()->CreateInstance(vk.GetInstanceProcAddr, ici);
    res = vk.instance ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
  }
  else
  {
    res = vk.CreateInstance(&ici, nullptr, &vk.instance);
  }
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

  // PSXR_TEST_GPU picks a device by name substring (e.g. "llvmpipe"), otherwise the first. --xr: the runtime's.
  vk.gpu = gpus[0];
  if (s_xr)
  {
    vk.gpu = s_xr->Vulkan()->PickPhysicalDevice(vk.instance);
    if (!vk.gpu)
      return false;
  }
  const char* want = std::getenv("PSXR_TEST_GPU");
  for (VkPhysicalDevice gpu : gpus)
  {
    VkPhysicalDeviceProperties props;
    vk.GetPhysicalDeviceProperties(gpu, &props);
    if (want && std::strstr(props.deviceName, want) && !s_xr)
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
  // PSXR foveation: the shading rate attachment the PS2 core draws its targets with
  FS(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR, VkPhysicalDeviceFragmentShadingRateFeaturesKHR, "VK_KHR_fragment_shading_rate", 0),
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
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR:
      // PSXR foveation: the pipeline's and the attachment's rates only; no core writes a rate per primitive.
      static_cast<VkPhysicalDeviceFragmentShadingRateFeaturesKHR*>(s)->primitiveFragmentShadingRate = VK_FALSE;
      break;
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
  // PS2 on Turnip (the Frame's Adreno 750, S5): ARMSX2 asks for these two on Adreno only. Without the dynamic-state
  // one on the device the core still declares feedback loops per draw and calls vkCmdSetAttachmentFeedbackLoopEnableEXT
  // through a null pointer (duckstation test host 7f87327d0). Other GPUs mostly lack them; then they're left out.
  "VK_EXT_attachment_feedback_loop_dynamic_state", "VK_EXT_image_compression_control",
  // The older names ARMSX2 takes when the newer one is missing (Vulkan::PickCalibratedTimestampsName; Mali's ARM
  // rasterization order): only the names this GPU lists are enabled.
  "VK_EXT_calibrated_timestamps", "VK_ARM_rasterization_order_attachment_access",
  // PSP (PPSSPP): it asks for the swapchain set even with no surface; a windowed PSXR needs them anyway
  "VK_KHR_swapchain", "VK_KHR_present_id", "VK_KHR_present_wait", "VK_KHR_present_mode_fifo_latest_ready",
  // PSP on Turnip: PPSSPP asks for stencil export where the GPU has it (Adreno, AMD; not NVIDIA)
  "VK_EXT_shader_stencil_export",
  // PSXR foveation: the PS2 core's shading rate attachment (Foveated Rendering); its render passes need
  // VK_KHR_create_renderpass2 (above, or Vulkan 1.2)
  "VK_KHR_fragment_shading_rate",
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
  // Optional (1.3 core / VK_KHR_synchronization2): no complaint when missing.
  vk.QueueSubmit2 = reinterpret_cast<PFN_vkQueueSubmit2>(s_vk.GetDeviceProcAddr(s_vk.device, "vkQueueSubmit2"));
  vk.QueueSubmit2KHR = reinterpret_cast<PFN_vkQueueSubmit2>(s_vk.GetDeviceProcAddr(s_vk.device, "vkQueueSubmit2KHR"));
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
  VkResult res = VK_SUCCESS;
  if (s_xr)
  {
    vk.device = s_xr->Vulkan()->CreateDevice(vk.gpu, dci, vk.queue_family);
    res = vk.device ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
  }
  else
  {
    res = vk.CreateDevice(vk.gpu, &dci, nullptr, &vk.device);
  }
  if (res != VK_SUCCESS)
  {
    Log("vkCreateDevice (shared) failed: %d", static_cast<int>(res));
    return false;
  }
  vk.device_is_shared = true;
  { // PSXR foveation: the menu's lock and GET_FOVEATION's answer
    bool can = false;
    for (const auto& fs : chain.structs)
    {
      const auto* base = reinterpret_cast<const VkBaseOutStructure*>(fs.data());
      if (base->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR)
        can = reinterpret_cast<const VkPhysicalDeviceFragmentShadingRateFeaturesKHR*>(fs.data())
                ->attachmentFragmentShadingRate == VK_TRUE;
    }
    can = can && (vk.device_version >= VK_API_VERSION_1_2 || HaveExtension(vk.device_extensions, "VK_KHR_create_renderpass2"));
    if (const char* off = std::getenv("PSXR_NO_VRS"); off && *off == '1')
      can = false; // a test: the device as one without variable-rate shading
    PSXR::VR::Foveation::SetDeviceCanFoveate(can);
    Log("foveation: the shared device %s foveate (VK_KHR_fragment_shading_rate attachment)", can ? "can" : "can't");
  }
  LoadDeviceFunctions();
  vk.GetDeviceQueue(vk.device, vk.queue_family, 0, &vk.queue);
  { // PSXR next-rows: Dynamic Resolution times the cores' submits on this queue (vr/dynamic_res_timer.h).
    VkPhysicalDeviceProperties props{};
    vk.GetPhysicalDeviceProperties(vk.gpu, &props);
    PSXR::VR::DynamicRes::TimerDevice(vk.device, vk.queue_family, vk.GetDeviceProcAddr,
                                      qprops[vk.queue_family].timestampValidBits, props.limits.timestampPeriod);
  }
  if (s_xr)
  {
    // The session binds queue 0 of this family; the cores and the screen pass share it and its lock.
    vk.queue_lock = &s_xr->Queue();
    if (!s_xr->Start(vk.queue))
      return false;
  }
  return true;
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

// The shared queue is used by the cores, the screen pass and the OpenXR runtime (its frame calls, swapchain
// transitions): every submit and wait on it goes under the one lock.
VKAPI_ATTR VkResult VKAPI_CALL HostQueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo* submits,
                                               VkFence fence)
{
  if (queue != s_vk.queue)
    return s_vk.QueueSubmit(queue, count, submits, fence);
  QueueGuard lock;
  if (PSXR::VR::DynamicRes::Timing()) // PSXR next-rows: the game's GPU time
    return PSXR::VR::DynamicRes::TimedSubmit(s_vk.QueueSubmit, queue, count, submits, fence);
  return s_vk.QueueSubmit(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL HostQueueSubmit2(VkQueue queue, uint32_t count, const VkSubmitInfo2* submits,
                                                VkFence fence)
{
  const PFN_vkQueueSubmit2 real = s_vk.QueueSubmit2 ? s_vk.QueueSubmit2 : s_vk.QueueSubmit2KHR;
  if (queue != s_vk.queue)
    return real(queue, count, submits, fence);
  QueueGuard lock;
  if (PSXR::VR::DynamicRes::Timing()) // PSXR next-rows: the game's GPU time
    return PSXR::VR::DynamicRes::TimedSubmit2(real, queue, count, submits, fence);
  return real(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL HostQueueSubmit2KHR(VkQueue queue, uint32_t count, const VkSubmitInfo2* submits,
                                                   VkFence fence)
{
  const PFN_vkQueueSubmit2 real = s_vk.QueueSubmit2KHR ? s_vk.QueueSubmit2KHR : s_vk.QueueSubmit2;
  if (queue != s_vk.queue)
    return real(queue, count, submits, fence);
  QueueGuard lock;
  if (PSXR::VR::DynamicRes::Timing()) // PSXR next-rows: the game's GPU time
    return PSXR::VR::DynamicRes::TimedSubmit2(real, queue, count, submits, fence);
  return real(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL HostQueueWaitIdle(VkQueue queue)
{
  if (queue != s_vk.queue)
    return s_vk.QueueWaitIdle(queue);
  QueueGuard lock;
  return s_vk.QueueWaitIdle(queue);
}

VKAPI_ATTR VkResult VKAPI_CALL HostDeviceWaitIdle(VkDevice device)
{
  // Needs every queue of the device externally synchronised; the shared one is ours to lock, and
  // the second one too (pcsx2-qt's Flat presents on it).
  if (device != s_vk.device)
    return reinterpret_cast<PFN_vkDeviceWaitIdle>(s_vk.GetDeviceProcAddr(device, "vkDeviceWaitIdle"))(device);
  DeviceGuard lock;
  return s_vk.DeviceWaitIdle(device);
}

// Wrapped device functions, for both proc-addr paths (cores load device functions through either).
PFN_vkVoidFunction WrappedDeviceFunction(const char* name)
{
  if (!std::strcmp(name, "vkQueueSubmit"))
    return s_vk.QueueSubmit ? reinterpret_cast<PFN_vkVoidFunction>(HostQueueSubmit) : nullptr;
  if (!std::strcmp(name, "vkQueueSubmit2"))
    return s_vk.QueueSubmit2 ? reinterpret_cast<PFN_vkVoidFunction>(HostQueueSubmit2) : nullptr;
  if (!std::strcmp(name, "vkQueueSubmit2KHR"))
    return s_vk.QueueSubmit2KHR ? reinterpret_cast<PFN_vkVoidFunction>(HostQueueSubmit2KHR) : nullptr;
  if (!std::strcmp(name, "vkQueueWaitIdle"))
    return s_vk.QueueWaitIdle ? reinterpret_cast<PFN_vkVoidFunction>(HostQueueWaitIdle) : nullptr;
  if (!std::strcmp(name, "vkDeviceWaitIdle"))
    return s_vk.DeviceWaitIdle ? reinterpret_cast<PFN_vkVoidFunction>(HostDeviceWaitIdle) : nullptr;
  return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HostGetDeviceProcAddr(VkDevice device, const char* name)
{
  if (!std::strcmp(name, "vkGetDeviceProcAddr"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostGetDeviceProcAddr);
  if (!std::strcmp(name, "vkDestroyDevice"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostDestroyDevice);
  if (device == s_vk.device)
  {
    if (PFN_vkVoidFunction f = WrappedDeviceFunction(name))
      return f;
  }
  return s_vk.GetDeviceProcAddr(device, name);
}

// The instance's version, not the loader's: a core that adopts the instance (PPSSPP) sizes its feature use by it.
VKAPI_ATTR VkResult VKAPI_CALL HostEnumerateInstanceVersion(uint32_t* version)
{
  *version = s_vk.api_version;
  return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HostGetInstanceProcAddr(VkInstance instance, const char* name)
{
  if (!std::strcmp(name, "vkEnumerateInstanceVersion"))
    return reinterpret_cast<PFN_vkVoidFunction>(HostEnumerateInstanceVersion);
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
  if (instance && s_vk.device)
  {
    if (PFN_vkVoidFunction f = WrappedDeviceFunction(name))
      return f;
  }
  return s_vk.GetInstanceProcAddr(instance, name);
}

//////////////////////////////////////////////////////////////////////////
// Start and stop
//////////////////////////////////////////////////////////////////////////

bool StartVulkan(const FrontendOptions& options, VR::Runtime* xr)
{
  s_opt = options;
  s_xr = xr;
  if (!LoadVulkan() || !CreateInstance())
    return false;
  if (!s_opt.probe && !CreateSharedDevice())
    return false;
  return true;
}

void StopVulkan(std::unique_ptr<VR::Runtime>& xr)
{
  if (xr)
  {
    // The session, then the device and the instance (the bridge made them), then the XR instance. The messenger
    // goes between the device and the instance, so validation still reports what cores left on the device.
    xr->Vulkan()->SetBeforeInstanceDestroy([](VkInstance instance) {
      if (s_vk.messenger)
        s_vk.DestroyDebugUtilsMessengerEXT(instance, s_vk.messenger, nullptr);
      s_vk.messenger = VK_NULL_HANDLE;
    });
    s_tag = "teardown";
    if (s_vk.queue)
    {
      QueueGuard lock;
      PSXR::VR::DynamicRes::TimerDeviceGone(s_vk.queue); // PSXR next-rows
    }
    xr->Shutdown();
    xr.reset();
    s_xr = nullptr;
    s_tag = "host";
    s_vk.device = VK_NULL_HANDLE;
    s_vk.instance = VK_NULL_HANDLE;
  }
  if (s_vk.device && s_vk.device_is_shared)
  {
    s_vk.DeviceWaitIdle(s_vk.device);
    PSXR::VR::DynamicRes::TimerDeviceGone(VK_NULL_HANDLE); // PSXR next-rows: the device is idle
    Log("destroying the shared device (validation reports objects cores left on it)");
    s_tag = "teardown";
    s_vk.DestroyDevice(s_vk.device, nullptr);
    s_tag = "host";
  }
  if (s_vk.messenger)
    s_vk.DestroyDebugUtilsMessengerEXT(s_vk.instance, s_vk.messenger, nullptr);
  if (s_vk.instance)
    s_vk.DestroyInstance(s_vk.instance, nullptr);
  // PSXR qt-cores: a StartVulkan may follow (pcsx2-qt: the headset's device, then a Flat one): nothing of these
  // is left over.
  s_vk.device = VK_NULL_HANDLE;
  s_vk.instance = VK_NULL_HANDLE;
  s_vk.messenger = VK_NULL_HANDLE;
  s_vk.gpu = VK_NULL_HANDLE;
  s_vk.queue = VK_NULL_HANDLE;
  s_vk.device_is_shared = false;
  s_vk.device_extensions.clear();
  s_vk.device_queues.clear();
  s_vk.available_device_extensions.clear();
  s_vk.queue_lock = &s_vk.own_queue_lock;
  s_xr = nullptr;
}

const std::map<std::string, unsigned>& ValidationErrors()
{
  return s_validation_errors;
}

const std::map<std::string, unsigned>& ValidationWarnings()
{
  return s_validation_warnings;
}

} // namespace PSXR::Libretro
