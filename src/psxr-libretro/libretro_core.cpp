// SPDX-FileCopyrightText: 2019-2024 Connor McLaughlin <stenzek@gmail.com>
// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// libretro frontend for the PSXR PS1 core.
// The Host:: side is DuckStation's regression test host (src/duckstation-regtest/regtest_host.cpp) reshaped for
// libretro: one frame per retro_run, Vulkan only, and the device made by the frontend through negotiation
// interface v2 (the core picks queue, extensions and features, the frontend calls vkCreateDevice), the same
// scheme SwanStation's libretro frontend uses.

#include "core/texture_replacements.h"
#include "core/achievements.h"
#include "core/analog_controller.h"
#include "psxr_libretro_world_scale.h" // PSXR_GET_HEAD_OFFSET

#include "core/bios.h"
#include "core/bus.h"
#include "core/cheats.h"
#include "core/controller.h"
#include "core/cpu_core.h"
#include "core/fullscreen_ui.h"
#include "core/game_list.h"
#include "core/gpu.h"
#include "core/host.h"
#include "core/psxr_stereo.h"
#include "core/settings.h"
#include "core/spu.h"
#include "core/system.h"

#include "util/audio_stream.h"
#include "util/cd_image.h"
#include "util/gpu_device.h"
#include "util/imgui_fullscreen.h"
#include "util/imgui_manager.h"
#include "util/input_manager.h"
#include "util/page_fault_handler.h"
#include "util/platform_misc.h"
#include "util/psxr_foveation.h"
#include "util/vulkan_device.h"
#include "util/vulkan_loader.h"
#include "util/vulkan_texture.h"

#include "common/error.h"
#include "common/file_system.h"
#include "common/log.h"
#include "common/memory_settings_interface.h"
#include "common/path.h"
#include "common/small_string.h"
#include "common/string_util.h"

#include "libretro.h"

#include <optional>
#include "libretro_vulkan.h"
#include "psxr_libretro_depth.h"
#include "psxr_libretro_foveation.h"
#include "test_host/psxr_libretro_vr.h"
#include "psxr_libretro_memory.h" // PSXR next-memory

#include "disc_control.h" // PSXR disc control
#include "immersive.h" // PSXR Immersive (ps1-immersive lane)
#include "layers.h"    // PSXR layers (ps1-layers lane)

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include "common/windows_headers.h"
#else
#include <dlfcn.h>
#endif

Log_SetChannel(PSXRLibretro);

namespace {
struct CoreState
{
  retro_environment_t environment = nullptr;
  retro_video_refresh_t video_refresh = nullptr;
  retro_audio_sample_batch_t audio_batch = nullptr;
  retro_input_poll_t input_poll = nullptr;
  retro_input_state_t input_state = nullptr;
  retro_log_printf_t log = nullptr;

  retro_hw_render_callback hw_render = {};
  const retro_hw_render_interface_vulkan* vulkan = nullptr;
  retro_vulkan_create_device_wrapper_t create_device_wrapper = nullptr;
  void* create_device_opaque = nullptr;

  std::unique_ptr<MemorySettingsInterface> settings;
  std::string game_path;
  std::string system_directory;
  std::string save_directory;
  bool process_started = false;
  bool booted = false;

  std::unique_ptr<GPUTexture> output_texture;
  std::unique_ptr<GPUTexture> depth_texture; // PSXR: the shown frame's depth (R32F), same size as output_texture

  // PSXR Geometry 3D / depth: what the frontend was last told.
  bool views_sent = false; // views (any) sent since the last "none"
  bool views_sbs = false;
  bool views_tracked = false;
  unsigned views_eye_width = 0, views_height = 0;
  bool poses_refused = false; // the frontend said no to PSXR_SET_VIEW_POSES: not again this session
  unsigned geometry_width = 0, geometry_height = 0;
  float geometry_aspect = 0.0f;
  bool depth_refused = false;  // the frontend said no to PSXR_SET_DEPTH_IMAGE: not again this session
  int known_3d_sent = -1;      // psxr_ps1_known_3d, the same
  int has_3d_sent = -1;        // psxr_ps1_has_3d last sent with SET_VARIABLE
  const char* pad_mode_sent = nullptr; // psxr_ps1_pad_mode last sent with SET_VARIABLE
  bool analog_held = false;    // the Analog button last frame
  std::vector<AudioStream::SampleType> audio_buffer;
};
} // namespace

// The host's input id for the DualShock's Analog button (src/vr/libretro/psxr_libretro_vr.h).
#ifndef PSXR_DEVICE_ID_JOYPAD_ANALOG
#define PSXR_DEVICE_ID_JOYPAD_ANALOG 16
#endif

// The host's memory id for the scratchpad (the same header): its achievements read it.
#ifndef PSXR_MEMORY_SCRATCHPAD
#define PSXR_MEMORY_SCRATCHPAD 0x5053
#endif

static CoreState s_core;

static constexpr u32 AUDIO_SAMPLE_RATE = 44100;
static constexpr const char* CORE_NAME = "PSXR PS1";

//////////////////////////////////////////////////////////////////////////
// Logging
//////////////////////////////////////////////////////////////////////////

static void LibretroLogCallback(void* user, const char* channel, const char* function, LOGLEVEL level,
                                std::string_view message)
{
  if (!s_core.log)
    return;

  retro_log_level rlevel;
  switch (level)
  {
    case LOGLEVEL_ERROR:
      rlevel = RETRO_LOG_ERROR;
      break;
    case LOGLEVEL_WARNING:
      rlevel = RETRO_LOG_WARN;
      break;
    case LOGLEVEL_INFO:
      rlevel = RETRO_LOG_INFO;
      break;
    default:
      rlevel = RETRO_LOG_DEBUG;
      break;
  }

  s_core.log(rlevel, "[%s] %.*s\n", channel, static_cast<int>(message.size()), message.data());
}

//////////////////////////////////////////////////////////////////////////
// Settings / core options
//////////////////////////////////////////////////////////////////////////

static const retro_variable s_core_variables[] = {
  {"psxr_ps1_renderer", "Renderer; vulkan|software"},
  {"psxr_ps1_resolution_scale", "Internal Resolution; 1|2|3|4|5|6|7|8|9|10|11|12|13|14|15|16"},
  // The names are Settings::GetTextureFilterName's. Only the filters that keep hard edges: the others blend their
  // edges, which needs dual-source blending (gpu_hw.cpp falls back to Nearest without it).
  {"psxr_ps1_texture_filter", "Texture Filter; Nearest|BilinearBinAlpha|JINC2BinAlpha|xBRBinAlpha"},
  {"psxr_ps1_pgxp", "PGXP Geometry Correction; enabled|disabled"},
  // PSXR Geometry 3D (core/psxr_stereo.h). geometry and zbuffer turn PGXP and its depth buffer on.
  {"psxr_ps1_stereo", "Stereoscopic 3D; disabled|geometry|zbuffer"},
  {"psxr_ps1_stereo_separation",
   "3D Depth (percent of default); 100|0|10|20|30|40|50|60|70|80|90|110|120|130|140|150|160|170|180|190|200"},
  {"psxr_ps1_stereo_convergence", "3D Convergence; 0|-100|-90|-80|-70|-60|-50|-40|-30|-20|-10|10|20|30|40|50|60|70|80|"
                                  "90|100"},
  {"psxr_ps1_hud_depth", "HUD Depth; 0|-50|-40|-30|-20|-10|10|20|30|40|50"},
  {"psxr_ps1_3d_fov", "3D Field of View; 100|110|120|130|140|150|160"},
  {"psxr_ps1_dominant_eye", "Dominant Eye; both|left|right"},
  {"psxr_ps1_window_parallax", "Window Parallax; disabled|enabled"},
  {"psxr_depth", "Depth Layer; disabled|enabled"},
  // Read back: the core sets it (SET_VARIABLE) once the game draws 3D, so the frontend can offer 2D modes instead.
  {"psxr_ps1_has_3d", "Game Has 3D (set by the core); false|true"},
  // Read back: it has been 3D for long enough to stay a 3D game. The frontend keeps it and says 3d the next time.
  {"psxr_ps1_known_3d", "Game Is 3D For Good (set by the core); false|true"},
  {"psxr_ps1_game_type", "Game Type; auto|2d|3d"},
  // Read back: controller 1's mode, and whether the game holds it there (the Analog button then does nothing).
  {"psxr_ps1_pad_mode", "Controller Mode (set by the core); digital|analog|digital_locked|analog_locked"},
  // PSXR settings entries (the mods lane's catalogue): free text from the frontend, "Section/Key=value" pairs
  // separated by ';' (e.g. "GPU/WidescreenHack=true;Display/AspectRatio=16:9"), set on DuckStation's settings.
  {"psxr_ps1_ini", "Extra Settings (set by the frontend); "},
  // The player's BIOS folder, searched after the system directory (free text from the frontend).
  {"psxr_ps1_bios_dir", "BIOS Folder (set by the frontend); "},
  {nullptr, nullptr},
};

static const char* GetCoreVariable(const char* key)
{
  retro_variable var = {key, nullptr};
  if (s_core.environment && s_core.environment(RETRO_ENVIRONMENT_GET_VARIABLE, &var))
    return var.value;
  return nullptr;
}

// psxr_ps1_ini: the pairs in force, each with what the settings had under it, put back before the core options
// are applied again (so the options and a new value start from the same settings) and when the value changes.
struct IniPair
{
  std::string section, key, value;
  bool had = false;
  std::string before;
};
static std::string s_ini_value;
static std::vector<IniPair> s_ini_pairs;

/// "Section/Key=value;..." (the first '/' ends the section); pairs without a '/' or '=' are skipped.
static std::vector<IniPair> ParseIni(std::string_view rest, bool log)
{
  std::vector<IniPair> pairs;
  while (!rest.empty())
  {
    const size_t semi = rest.find(';');
    std::string_view pair = StringUtil::StripWhitespace(rest.substr(0, semi));
    rest = semi == std::string_view::npos ? std::string_view() : rest.substr(semi + 1);
    const size_t slash = pair.find('/');
    const size_t eq = pair.find('=');
    if (slash == std::string_view::npos || eq == std::string_view::npos || slash > eq)
    {
      if (!pair.empty() && log)
        WARNING_LOG("psxr_ps1_ini: '{}' is no Section/Key=value", pair);
      continue;
    }
    IniPair p;
    p.section = std::string(StringUtil::StripWhitespace(pair.substr(0, slash)));
    p.key = std::string(StringUtil::StripWhitespace(pair.substr(slash + 1, eq - slash - 1)));
    p.value = std::string(StringUtil::StripWhitespace(pair.substr(eq + 1)));
    if (p.section.empty() || p.key.empty())
      continue;
    if (log)
      INFO_LOG("psxr_ps1_ini: {}/{} = {}", p.section, p.key, p.value);
    pairs.push_back(std::move(p));
  }
  return pairs;
}

static std::optional<std::string> ReadSetting(SettingsInterface& si, const std::string& section, const std::string& key)
{
  if (!si.ContainsValue(section.c_str(), key.c_str()))
    return std::nullopt;
  return si.GetStringValue(section.c_str(), key.c_str());
}

static bool ApplyCoreOptionsOnly();

/// Core options -> DuckStation settings, then psxr_ps1_ini's pairs over them. Returns true if anything changed.
static bool s_window_parallax = false; // psxr_ps1_window_parallax

static bool ApplyCoreOptions()
{
  SettingsInterface& si = *s_core.settings;
  const char* v = GetCoreVariable("psxr_ps1_ini");
  const std::string value = v ? v : "";
  const bool new_value = value != s_ini_value;
  if (new_value && value.empty())
    INFO_LOG("psxr_ps1_ini: off");
  std::vector<IniPair> next = ParseIni(value, new_value);

  // What each key the old or the new pairs touch reads now.
  std::vector<std::pair<std::string, std::string>> touched;
  for (const std::vector<IniPair>* list : {&s_ini_pairs, &next})
    for (const IniPair& p : *list)
      if (std::find(touched.begin(), touched.end(), std::make_pair(p.section, p.key)) == touched.end())
        touched.emplace_back(p.section, p.key);
  std::vector<std::optional<std::string>> was;
  for (const auto& [section, key] : touched)
    was.push_back(ReadSetting(si, section, key));

  // The settings under the old pairs back, newest first.
  for (auto it = s_ini_pairs.rbegin(); it != s_ini_pairs.rend(); ++it)
  {
    if (it->had)
      si.SetStringValue(it->section.c_str(), it->key.c_str(), it->before.c_str());
    else
      si.DeleteValue(it->section.c_str(), it->key.c_str());
  }

  const bool options = ApplyCoreOptionsOnly();

  for (IniPair& p : next)
  {
    const std::optional<std::string> under = ReadSetting(si, p.section, p.key);
    p.had = under.has_value();
    p.before = under.value_or(std::string());
    si.SetStringValue(p.section.c_str(), p.key.c_str(), p.value.c_str());
  }
  s_ini_pairs = std::move(next);
  s_ini_value = value;

  bool ini = false;
  for (size_t i = 0; i < touched.size(); i++)
    ini |= ReadSetting(si, touched[i].first, touched[i].second) != was[i];
  return options || ini;
}

static bool ApplyCoreOptionsOnly()
{
  SettingsInterface& si = *s_core.settings;
  bool changed = false;

  const char* renderer_value = GetCoreVariable("psxr_ps1_renderer");
  const GPURenderer renderer = (renderer_value && std::strcmp(renderer_value, "software") == 0) ?
                                 GPURenderer::Software :
                                 GPURenderer::HardwareVulkan;
  if (si.GetStringValue("GPU", "Renderer") != Settings::GetRendererName(renderer))
  {
    si.SetStringValue("GPU", "Renderer", Settings::GetRendererName(renderer));
    changed = true;
  }

  const char* scale_value = GetCoreVariable("psxr_ps1_resolution_scale");
  const s32 scale = std::clamp(scale_value ? StringUtil::FromChars<s32>(scale_value).value_or(1) : 1, 1, 16);
  if (si.GetIntValue("GPU", "ResolutionScale", 1) != scale)
  {
    si.SetIntValue("GPU", "ResolutionScale", scale);
    changed = true;
  }

  // Sprites follow it: SpriteTextureFilter is left out of the settings, which means the same filter.
  const char* filter_value = GetCoreVariable("psxr_ps1_texture_filter");
  const GPUTextureFilter filter =
    Settings::ParseTextureFilterName(filter_value ? filter_value : "").value_or(Settings::DEFAULT_GPU_TEXTURE_FILTER);
  if (si.GetStringValue("GPU", "TextureFilter", Settings::GetTextureFilterName(Settings::DEFAULT_GPU_TEXTURE_FILTER)) !=
      Settings::GetTextureFilterName(filter))
  {
    si.SetStringValue("GPU", "TextureFilter", Settings::GetTextureFilterName(filter));
    changed = true;
  }

  // PGXP is on by default: has_3d (psxr_ps1_has_3d) counts PGXP polygons, so it reads false while PGXP is off.
  // PSXR Geometry 3D and depth: live, read by the GPU each frame. They need PGXP with its depth buffer (and the
  // texture correction that gives the per-vertex w), and progressive output.
  PSXRStereo::Config& cfg = PSXRStereo::GetConfig();
  const auto int_option = [](const char* key, s32 def, s32 lo, s32 hi) {
    const char* v = GetCoreVariable(key);
    return std::clamp(v ? StringUtil::FromChars<s32>(v).value_or(def) : def, lo, hi);
  };
  const char* stereo_value = GetCoreVariable("psxr_ps1_stereo");
  cfg.mode = (stereo_value && std::strcmp(stereo_value, "geometry") == 0) ? PSXRStereo::Mode::Geometry :
             (stereo_value && std::strcmp(stereo_value, "zbuffer") == 0)  ? PSXRStereo::Mode::ZBuffer :
                                                                             PSXRStereo::Mode::Disabled;
  cfg.separation_pct = static_cast<u32>(int_option("psxr_ps1_stereo_separation", 100, 0, 200));
  cfg.convergence = int_option("psxr_ps1_stereo_convergence", 0, -100, 100);
  cfg.hud_depth = int_option("psxr_ps1_hud_depth", 0, -50, 50);
  cfg.fov_pct = static_cast<u32>(int_option("psxr_ps1_3d_fov", 100, 100, 160));
  const char* game_type_value = GetCoreVariable("psxr_ps1_game_type");
  cfg.game_type = (game_type_value && std::strcmp(game_type_value, "2d") == 0) ? PSXRStereo::GameType::Game2D :
                  (game_type_value && std::strcmp(game_type_value, "3d") == 0) ? PSXRStereo::GameType::Game3D :
                                                                                 PSXRStereo::GameType::Auto;
  const char* dominant_value = GetCoreVariable("psxr_ps1_dominant_eye");
  cfg.dominant = (dominant_value && std::strcmp(dominant_value, "left") == 0)  ? PSXRStereo::DominantEye::Left :
                 (dominant_value && std::strcmp(dominant_value, "right") == 0) ? PSXRStereo::DominantEye::Right :
                                                                                 PSXRStereo::DominantEye::Both;
  const char* parallax_value = GetCoreVariable("psxr_ps1_window_parallax");
  s_window_parallax = (parallax_value && std::strcmp(parallax_value, "enabled") == 0);
  const char* depth_value = GetCoreVariable("psxr_depth");
  cfg.depth = (depth_value && std::strcmp(depth_value, "enabled") == 0);
  const bool needs_depth_buffer = (cfg.mode != PSXRStereo::Mode::Disabled || cfg.depth);

  const char* pgxp_value = GetCoreVariable("psxr_ps1_pgxp");
  const bool pgxp = needs_depth_buffer || (!pgxp_value || std::strcmp(pgxp_value, "enabled") == 0);
  const auto set_bool = [&si, &changed](const char* section, const char* key, bool value, bool def) {
    if (si.GetBoolValue(section, key, def) != value)
    {
      si.SetBoolValue(section, key, value);
      changed = true;
    }
  };
  set_bool("GPU", "PGXPEnable", pgxp, false);
  set_bool("GPU", "PGXPDepthBuffer", needs_depth_buffer, false);
  if (needs_depth_buffer)
  {
    set_bool("GPU", "PGXPTextureCorrection", true, true);
    set_bool("GPU", "DisableInterlacing", true, true);
  }

  return changed;
}

static std::string GetCoreDirectory()
{
#ifdef _WIN32
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&GetCoreDirectory), &module))
  {
    return {};
  }
  std::wstring path(MAX_PATH, L'\0');
  DWORD length;
  while ((length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()))) == path.size())
    path.resize(path.size() * 2);
  path.resize(length);
  return std::string(Path::GetDirectory(StringUtil::WideStringToUTF8String(path)));
#else
  Dl_info info = {};
  if (dladdr(reinterpret_cast<const void*>(&GetCoreDirectory), &info) && info.dli_fname)
    return std::string(Path::GetDirectory(Path::Canonicalize(info.dli_fname)));
  return {};
#endif
}

static bool InitializeConfig()
{
  // Resources (game database, fonts, shaders) next to the core, or <system>/psxr/resources.
  EmuFolders::AppRoot = GetCoreDirectory();
  EmuFolders::Resources = Path::Combine(EmuFolders::AppRoot, "resources");
  if (!FileSystem::DirectoryExists(EmuFolders::Resources.c_str()) && !s_core.system_directory.empty())
    EmuFolders::Resources = Path::Combine(s_core.system_directory, "psxr/resources");

  // Everything the core writes (memory cards, cache) goes under the frontend's save directory.
  EmuFolders::DataRoot = Path::Combine(s_core.save_directory.empty() ? EmuFolders::AppRoot : s_core.save_directory,
                                       "psxr_ps1");

  // DuckStation's base settings layer can only be set once per process, so it outlives retro_deinit.
  if (!s_core.settings)
  {
    s_core.settings = std::make_unique<MemorySettingsInterface>();
    Host::Internal::SetBaseSettingsLayer(s_core.settings.get());
  }

  SettingsInterface& si = *s_core.settings;
  g_settings.Save(si, false);
  si.SetStringValue("GPU", "Renderer", Settings::GetRendererName(GPURenderer::HardwareVulkan));
  si.SetBoolValue("GPU", "ThreadedPresentation", false);
  si.SetBoolValue("GPU", "DisableShaderCache", false); // in <save directory>/psxr_ps1/cache
  si.SetBoolValue("Display", "VSync", false);
  si.SetStringValue("Pad1", "Type", Controller::GetControllerInfo(ControllerType::AnalogController)->name);
  si.SetStringValue("Pad2", "Type", Controller::GetControllerInfo(ControllerType::None)->name);
  si.SetStringValue("MemoryCards", "Card1Type", Settings::GetMemoryCardTypeName(MemoryCardType::PerGameTitle));
  si.SetStringValue("MemoryCards", "Card2Type", Settings::GetMemoryCardTypeName(MemoryCardType::None));
  si.SetStringValue("ControllerPorts", "MultitapMode", Settings::GetMultitapModeName(MultitapMode::Disabled));
  si.SetStringValue("Audio", "Backend", AudioStream::GetBackendName(AudioBackend::Null));
  si.SetIntValue("Audio", "BufferMS", 100);
  si.SetStringValue("Audio", "StretchMode", AudioStream::GetStretchModeName(AudioStretchMode::Off));
  si.SetBoolValue("Logging", "LogToConsole", false);
  si.SetBoolValue("Logging", "LogToFile", false);
  si.SetStringValue("Logging", "LogLevel", Settings::GetLogLevelName(LOGLEVEL_INFO));
  si.SetBoolValue("Main", "ApplyGameSettings", true);
  si.SetFloatValue("Main", "EmulationSpeed", 0.0f);
  si.SetBoolValue("Main", "SyncToHostRefreshRate", false);
  si.SetBoolValue("Cheevos", "Enabled", false);
  si.SetBoolValue("BIOS", "PatchFastBoot", false);

  // BIOS images live in the frontend's system directory, as with every other PS1 core.
  if (!s_core.system_directory.empty())
    si.SetStringValue("BIOS", "SearchDirectory", s_core.system_directory.c_str());
  // And in the folder the player keeps them in, when the frontend has another one.
  const char* bios_dir = GetCoreVariable("psxr_ps1_bios_dir");
  si.SetStringValue("BIOS", "PlayerDirectory", bios_dir ? bios_dir : "");

  // The frontend owns every input device.
  for (u32 i = 0; i < static_cast<u32>(InputSourceType::Count); i++)
    si.SetBoolValue("InputSources", InputManager::InputSourceToString(static_cast<InputSourceType>(i)), false);

  ApplyCoreOptions();

  EmuFolders::LoadConfig(si);
  FileSystem::EnsureDirectoryExists(EmuFolders::DataRoot.c_str(), true);
  EmuFolders::EnsureFoldersExist();

  // No OSD font needed; keep ImGui from looking for one.
  ImGuiManager::SetFontPathAndRange(std::string(), {0x0020, 0x00FF, 0, 0});
  return true;
}

//////////////////////////////////////////////////////////////////////////
// Vulkan negotiation (interface v2)
//////////////////////////////////////////////////////////////////////////

static VkDevice CallCreateDeviceWrapper(VkPhysicalDevice gpu, const VkDeviceCreateInfo* create_info, void* opaque)
{
  return s_core.create_device_wrapper(gpu, s_core.create_device_opaque, create_info);
}

static const VkApplicationInfo* GetVulkanApplicationInfo()
{
  static const VkApplicationInfo app_info = {VK_STRUCTURE_TYPE_APPLICATION_INFO,
                                             nullptr,
                                             "PSXR",
                                             VK_MAKE_VERSION(0, 1, 0),
                                             "PSXR",
                                             VK_MAKE_VERSION(0, 1, 0),
                                             VK_API_VERSION_1_1};
  return &app_info;
}

// The frontend calls this after retro_load_game; DuckStation's own device setup runs here, with vkCreateDevice
// replaced by the frontend's wrapper.
static bool CreateVulkanDevice2(retro_vulkan_context* context, VkInstance instance, VkPhysicalDevice gpu,
                                VkSurfaceKHR surface, PFN_vkGetInstanceProcAddr get_instance_proc_addr,
                                retro_vulkan_create_device_wrapper_t create_device_wrapper, void* opaque)
{
  if (g_gpu_device)
  {
    ERROR_LOG("create_device2 called with a device already present");
    return false;
  }

  s_core.create_device_wrapper = create_device_wrapper;
  s_core.create_device_opaque = opaque;

  const VulkanDevice::ExternalContext ec = {
    get_instance_proc_addr, instance, gpu, &CallCreateDeviceWrapper, nullptr, nullptr, nullptr, nullptr};
  VulkanDevice::SetExternalContext(&ec);

  Error error;
  if (!Host::CreateGPUDevice(RenderAPI::Vulkan, &error))
  {
    ERROR_LOG("Failed to create the Vulkan device: {}", error.GetDescription());
    VulkanDevice::SetExternalContext(nullptr);
    return false;
  }

  VulkanDevice& dev = VulkanDevice::GetInstance();
  context->gpu = dev.GetVulkanPhysicalDevice();
  context->device = dev.GetVulkanDevice();
  context->queue = dev.GetGraphicsQueue();
  context->queue_family_index = dev.GetGraphicsQueueFamilyIndex();
  context->presentation_queue = dev.GetGraphicsQueue();
  context->presentation_queue_family_index = dev.GetGraphicsQueueFamilyIndex();
  INFO_LOG("Vulkan device made through the frontend (queue family {})", context->queue_family_index);
  return true;
}

static void DestroyVulkanDevice()
{
  // Called by the frontend before it destroys the device.
  if (System::IsValid())
    System::ShutdownSystem(false);
  s_core.output_texture.reset();
  s_core.depth_texture.reset();
  PSXRLayers::DestroyDeviceObjects(); // PSXR layers (ps1-layers lane)
  Host::ReleaseGPUDevice();
  VulkanDevice::SetExternalContext(nullptr);
  s_core.booted = false;
}

static const retro_hw_render_context_negotiation_interface_vulkan s_vulkan_negotiation = {
  RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN,
  2,
  GetVulkanApplicationInfo,
  nullptr, // create_device: v1 is not supported, the frontend must make the device.
  DestroyVulkanDevice,
  nullptr, // create_instance: nothing special needed at instance level.
  CreateVulkanDevice2,
};

static bool BootSystem()
{
  if (!g_gpu_device)
  {
    ERROR_LOG("No Vulkan device: the frontend must support negotiation interface v2.");
    return false;
  }

  Error error;
  SystemBootParameters params(s_core.game_path);
  params.media_playlist_index = PSXRDisc::BootIndex();
  if (!System::BootSystem(std::move(params), &error))
  {
    ERROR_LOG("Failed to boot '{}': {}", s_core.game_path, error.GetDescription());
    if (error.GetDescription().find(BIOS::MISSING_BIOS_MESSAGE) != std::string::npos)
    {
      retro_message message = {BIOS::MISSING_BIOS_MESSAGE, 600};
      s_core.environment(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
    }
    // Past retro_load_game: ask the frontend to stop rather than run on with no picture.
    s_core.environment(RETRO_ENVIRONMENT_SHUTDOWN, nullptr);
    return false;
  }

  s_core.booted = true;
  PSXRDisc::OnBooted();
  return true;
}

static void HWContextReset()
{
  retro_hw_render_interface* ri = nullptr;
  if (!s_core.environment(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, &ri) || !ri ||
      ri->interface_type != RETRO_HW_RENDER_INTERFACE_VULKAN ||
      ri->interface_version != RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION)
  {
    ERROR_LOG("No usable Vulkan HW render interface");
    return;
  }

  s_core.vulkan = reinterpret_cast<const retro_hw_render_interface_vulkan*>(ri);
  VulkanDevice::SetExternalQueueLock(s_core.vulkan->lock_queue, s_core.vulkan->unlock_queue,
                                     s_core.vulkan->handle);

  if (!s_core.booted)
    BootSystem();
}

static void HWContextDestroy()
{
  s_core.vulkan = nullptr;
  VulkanDevice::SetExternalQueueLock(nullptr, nullptr, nullptr);
}

//////////////////////////////////////////////////////////////////////////
// Per-frame work
//////////////////////////////////////////////////////////////////////////

static void UpdateInput()
{
  Controller* controller = System::GetController(0);
  if (!controller || controller->GetType() != ControllerType::AnalogController)
    return;

  static constexpr std::array<std::pair<AnalogController::Button, unsigned>, 16> button_map = {{
    {AnalogController::Button::Up, RETRO_DEVICE_ID_JOYPAD_UP},
    {AnalogController::Button::Down, RETRO_DEVICE_ID_JOYPAD_DOWN},
    {AnalogController::Button::Left, RETRO_DEVICE_ID_JOYPAD_LEFT},
    {AnalogController::Button::Right, RETRO_DEVICE_ID_JOYPAD_RIGHT},
    {AnalogController::Button::Cross, RETRO_DEVICE_ID_JOYPAD_B},
    {AnalogController::Button::Circle, RETRO_DEVICE_ID_JOYPAD_A},
    {AnalogController::Button::Square, RETRO_DEVICE_ID_JOYPAD_Y},
    {AnalogController::Button::Triangle, RETRO_DEVICE_ID_JOYPAD_X},
    {AnalogController::Button::L1, RETRO_DEVICE_ID_JOYPAD_L},
    {AnalogController::Button::R1, RETRO_DEVICE_ID_JOYPAD_R},
    {AnalogController::Button::L2, RETRO_DEVICE_ID_JOYPAD_L2},
    {AnalogController::Button::R2, RETRO_DEVICE_ID_JOYPAD_R2},
    {AnalogController::Button::L3, RETRO_DEVICE_ID_JOYPAD_L3},
    {AnalogController::Button::R3, RETRO_DEVICE_ID_JOYPAD_R3},
    {AnalogController::Button::Select, RETRO_DEVICE_ID_JOYPAD_SELECT},
    {AnalogController::Button::Start, RETRO_DEVICE_ID_JOYPAD_START},
  }};

  for (const auto& [button, id] : button_map)
  {
    const s16 pressed = s_core.input_state(0, RETRO_DEVICE_JOYPAD, 0, id);
    controller->SetBindState(static_cast<u32>(button), pressed ? 1.0f : 0.0f);
  }

  // Analog: DuckStation switches the mode at every call with the button down, so only as it goes down.
  const bool analog = s_core.input_state(0, RETRO_DEVICE_JOYPAD, 0, PSXR_DEVICE_ID_JOYPAD_ANALOG) != 0;
  if (analog && !s_core.analog_held)
    controller->SetBindState(static_cast<u32>(AnalogController::Button::Analog), 1.0f);
  s_core.analog_held = analog;

  // Sticks: libretro gives -0x8000..0x7fff per axis, DuckStation wants two half axes per axis.
  static constexpr u32 HALF_AXIS_BASE = static_cast<u32>(AnalogController::Button::Count);
  auto set_axis = [controller](unsigned stick, unsigned axis, AnalogController::HalfAxis negative,
                               AnalogController::HalfAxis positive) {
    const float value = static_cast<float>(s_core.input_state(0, RETRO_DEVICE_ANALOG, stick, axis)) / 32767.0f;
    controller->SetBindState(HALF_AXIS_BASE + static_cast<u32>(negative), std::max(-value, 0.0f));
    controller->SetBindState(HALF_AXIS_BASE + static_cast<u32>(positive), std::max(value, 0.0f));
  };
  set_axis(RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, AnalogController::HalfAxis::LLeft,
           AnalogController::HalfAxis::LRight);
  set_axis(RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, AnalogController::HalfAxis::LUp,
           AnalogController::HalfAxis::LDown);
  set_axis(RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, AnalogController::HalfAxis::RLeft,
           AnalogController::HalfAxis::RRight);
  set_axis(RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, AnalogController::HalfAxis::RUp,
           AnalogController::HalfAxis::RDown);
}

// The libretro view of a Vulkan texture, as the frontend samples it.
static retro_vulkan_image MakeRetroImage(VulkanTexture* vtex)
{
  retro_vulkan_image image = {};
  image.image_view = vtex->GetView();
  image.image_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  image.create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  image.create_info.image = vtex->GetImage();
  image.create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  image.create_info.format = vtex->GetVkFormat();
  image.create_info.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                  VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
  image.create_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return image;
}

static bool EnsureTexture(std::unique_ptr<GPUTexture>& tex, u32 width, u32 height, GPUTexture::Format format)
{
  if (tex && tex->GetWidth() == width && tex->GetHeight() == height && tex->GetFormat() == format)
    return true;
  tex.reset();
  tex = g_gpu_device->FetchTexture(width, height, 1, 1, 1, GPUTexture::Type::RenderTarget, format);
  if (!tex)
    ERROR_LOG("Failed to create {}x{} output texture", width, height);
  return static_cast<bool>(tex);
}

// PSXR: the one place SET_VIDEO_VIEWS is sent (Geometry 3D and Immersive together), when anything changes:
// - side by side (Geometry 3D): each eye's half;
// - one picture drawn by the head camera (Immersive, no Geometry 3D): the whole frame for both eyes;
// - neither: no views (a flat frame).
// RETRO_VIDEO_VIEWS_FLAG_TRACKED when the frame was drawn for the head pose (Immersive), either layout.
static void SendViews(bool sbs, bool tracked, unsigned eye_width, unsigned height)
{
  const bool any = sbs || tracked;
  if (any == s_core.views_sent && (!any || (sbs == s_core.views_sbs && tracked == s_core.views_tracked &&
                                            eye_width == s_core.views_eye_width && height == s_core.views_height)))
    return;
  s_core.views_sent = any;
  s_core.views_sbs = sbs;
  s_core.views_tracked = tracked;
  s_core.views_eye_width = eye_width;
  s_core.views_height = height;

  static retro_video_view views[2];
  const float aspect = height ? static_cast<float>(eye_width) / static_cast<float>(height) : 0.0f;
  views[0] = {0, 0, eye_width, height, 0, RETRO_VIDEO_VIEW_EYE_LEFT, aspect};
  views[1] = {sbs ? eye_width : 0, 0, eye_width, height, 0, RETRO_VIDEO_VIEW_EYE_RIGHT, aspect};
  retro_video_views info = {};
  info.views = any ? views : nullptr;
  info.num_views = any ? 2 : 0;
  info.flags = tracked ? RETRO_VIDEO_VIEWS_FLAG_TRACKED : 0;
  info.reference_space = RETRO_VR_REFERENCE_SPACE_LOCAL;
  s_core.environment(RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &info);
  INFO_LOG("Views: {}{}", sbs ? "side by side" : (tracked ? "one picture for both eyes" : "none"),
           tracked ? ", tracked" : "");
}

// The frame's size and aspect: a side-by-side frame is twice as wide, so its aspect is twice the game's (the
// frontend takes one eye's share of it).
static void SendGeometry(unsigned width, unsigned height, bool sbs)
{
  const float aspect = g_gpu->ComputeDisplayAspectRatio() * (sbs ? 2.0f : 1.0f);
  if (width == s_core.geometry_width && height == s_core.geometry_height && aspect == s_core.geometry_aspect)
    return;
  s_core.geometry_width = width;
  s_core.geometry_height = height;
  s_core.geometry_aspect = aspect;
  const u32 scale = std::max<u32>(g_settings.gpu_resolution_scale, 1u);
  retro_game_geometry geometry = {};
  geometry.base_width = width;
  geometry.base_height = height;
  geometry.max_width = 2048 * scale;
  geometry.max_height = 512 * scale;
  geometry.aspect_ratio = aspect;
  s_core.environment(RETRO_ENVIRONMENT_SET_GEOMETRY, &geometry);
}

// psxr_ps1_has_3d is read back by the frontend: the core sets it whenever it changes.
static void SendHas3D()
{
  const bool known_3d = PSXRStereo::GetStatus().known_3d;
  if (s_core.known_3d_sent != static_cast<int>(known_3d))
  {
    s_core.known_3d_sent = static_cast<int>(known_3d);
    retro_variable known = {"psxr_ps1_known_3d", known_3d ? "true" : "false"};
    s_core.environment(RETRO_ENVIRONMENT_SET_VARIABLE, &known);
    INFO_LOG("psxr_ps1_known_3d = {}", known.value);
  }
  const bool has_3d = PSXRStereo::GetStatus().has_3d;
  if (s_core.has_3d_sent == static_cast<int>(has_3d))
    return;
  s_core.has_3d_sent = static_cast<int>(has_3d);
  retro_variable var = {"psxr_ps1_has_3d", has_3d ? "true" : "false"};
  s_core.environment(RETRO_ENVIRONMENT_SET_VARIABLE, &var);
  INFO_LOG("psxr_ps1_has_3d = {} ({} 3D draws of {} last frame, {}% of its picture)", var.value,
           PSXRStereo::GetStatus().draws_3d, PSXRStereo::GetStatus().draws, PSXRStereo::GetStatus().share_3d / 10);
}

// psxr_ps1_pad_mode is read back by the frontend, for its Analog button.
static void SendPadMode()
{
  const Controller* controller = System::GetController(0);
  if (!controller || controller->GetType() != ControllerType::AnalogController)
    return;
  const bool locked = static_cast<const AnalogController*>(controller)->IsAnalogLocked();
  const char* mode = controller->InAnalogMode() ? (locked ? "analog_locked" : "analog") :
                                                  (locked ? "digital_locked" : "digital");
  if (s_core.pad_mode_sent == mode)
    return;
  s_core.pad_mode_sent = mode;
  retro_variable var = {"psxr_ps1_pad_mode", mode};
  s_core.environment(RETRO_ENVIRONMENT_SET_VARIABLE, &var);
}

static void PresentFrame()
{
  SendHas3D();
  SendPadMode();

  const s32 width = g_gpu ? g_gpu->GetDisplayTextureViewWidth() : 0;
  const s32 height = g_gpu ? g_gpu->GetDisplayTextureViewHeight() : 0;
  if (width <= 0 || height <= 0 || !s_core.vulkan)
  {
    s_core.video_refresh(nullptr, 0, 0, 0);
    return;
  }

  // Geometry 3D: both eyes side by side (each the game's picture size). Depth: same size and halves as the colour.
  const PSXRStereo::Config& cfg = PSXRStereo::GetConfig();
  bool sbs = (cfg.mode == PSXRStereo::Mode::Geometry && g_gpu->IsHardwareRenderer());
  bool want_depth = (cfg.depth || cfg.mode == PSXRStereo::Mode::ZBuffer) && !s_core.depth_refused &&
                    g_gpu->IsHardwareRenderer();
  const u32 out_width = static_cast<u32>(width) * (sbs ? 2u : 1u);
  if (!EnsureTexture(s_core.output_texture, out_width, static_cast<u32>(height), GPUTexture::Format::RGBA8) ||
      (want_depth &&
       !EnsureTexture(s_core.depth_texture, out_width, static_cast<u32>(height), GPUTexture::Format::R32F)))
  {
    s_core.video_refresh(nullptr, 0, 0, 0);
    return;
  }
  // When the depth stops, the last image is kept (not released): the frontend may still hold it, and the contract
  // says it stays valid until the next call. It goes with the device (or a size change while sending).

  // Aspect ratio is reported through av_info/SET_GEOMETRY; the frame itself is the internal-resolution image.
  if (sbs || want_depth)
  {
    if (!g_gpu->PSXRRenderEyes(s_core.output_texture.get(), want_depth ? s_core.depth_texture.get() : nullptr, sbs))
    {
      s_core.video_refresh(nullptr, 0, 0, 0);
      return;
    }
  }
  else if (!g_gpu->RenderDisplayToTexture(s_core.output_texture.get(), false))
  {
    s_core.video_refresh(nullptr, 0, 0, 0);
    return;
  }

  // Immersive: was the shown picture drawn by the head camera, and for which poses (contract: "Poses of the shown
  // frame"). Two eyes of their own only when the right half really is a right eye.
  retro_vr_frame_state poses = {};
  const bool tracked =
    PSXRImmersive::ShownPoses(&poses, sbs && PSXRStereo::GetStatus().right_shown);
  SendViews(sbs, tracked, static_cast<unsigned>(width), static_cast<unsigned>(height));
  SendGeometry(out_width, static_cast<unsigned>(height), sbs);
  if (tracked && !s_core.poses_refused)
  {
    // Before the frame is handed over. A host without it uses its latest GET_VR_FRAME_STATE answer.
    if (!s_core.environment(RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES, &poses))
    {
      INFO_LOG("The frontend takes no view poses: not sending them again this session");
      s_core.poses_refused = true;
    }
  }

  VulkanTexture* vtex = static_cast<VulkanTexture*>(s_core.output_texture.get());
  VulkanTexture* dtex = want_depth ? static_cast<VulkanTexture*>(s_core.depth_texture.get()) : nullptr;
  VulkanTexture* const submit[2] = {vtex, dtex};
  VulkanDevice::GetInstance().SubmitTexturesForExternalUse(submit, dtex ? 2u : 1u, false);

  const retro_vulkan_image image = MakeRetroImage(vtex);
  s_core.vulkan->set_image(s_core.vulkan->handle, &image, 0, nullptr, VK_QUEUE_FAMILY_IGNORED);

  // PSXR depth: PGXP's w (GTE SZ / 32768, linear in eye distance; 1 where nothing 3D was drawn), after set_image
  // and before the frame is handed over.
  if (dtex)
  {
    static retro_vulkan_image depth_image;
    depth_image = MakeRetroImage(dtex);
    retro_psxr_depth_image depth = {};
    depth.version = 1;
    depth.image = &depth_image;
    depth.near_z = 0.0f;
    depth.far_z = 0.0f;
    depth.flags = RETRO_PSXR_DEPTH_LINEAR;
    if (!s_core.environment(RETRO_ENVIRONMENT_PSXR_SET_DEPTH_IMAGE, &depth))
    {
      INFO_LOG("The frontend takes no depth image: not sending it again this session");
      s_core.depth_refused = true;
    }
  }

  s_core.video_refresh(RETRO_HW_FRAME_BUFFER_VALID, out_width, static_cast<unsigned>(height), 0);

  // PSXR layers (ps1-layers lane): after video_refresh, a flat frame only.
  PSXRLayers::AfterPresent(s_core.environment, sbs ? nullptr : s_core.output_texture.get());
}

// PSXR foveation (util/psxr_foveation.h): the host's answer. False: it can't foveate (or doesn't know the call).
static bool AskFoveation()
{
  retro_psxr_foveation f = {};
  f.version = 1;
  if (!s_core.environment(RETRO_ENVIRONMENT_PSXR_GET_FOVEATION, &f) || f.version < 1)
    return false;
  PSXRFoveation::Frame frame;
  frame.level = std::min(f.level, 3u);
  frame.inner = f.inner_radius;
  frame.middle = std::max(f.inner_radius, f.middle_radius);
  frame.middle_rate = static_cast<u8>(f.middle_rate);
  frame.outer_rate = static_cast<u8>(f.outer_rate);
  for (int e = 0; e < 2; e++)
  {
    frame.u[e] = f.eye[e].u;
    frame.v[e] = f.eye[e].v;
  }
  frame.gaze = (f.flags & RETRO_PSXR_FOVEATION_GAZE) != 0;
  frame.serial = f.serial;
  const PSXRFoveation::Frame& old = PSXRFoveation::GetFrame();
  if (frame.level != old.level)
  {
    // Never the centres: with eye tracking they are where the player looks.
    INFO_LOG("Foveation: level {}, rings {:.2f}/{:.2f}, rates {}/{}{}", frame.level, frame.inner, frame.middle,
             frame.middle_rate, frame.outer_rate, frame.gaze ? " (gaze)" : "");
  }
  PSXRFoveation::SetFrame(frame);
  return true;
}

// A test: PSXR_PERF_SECONDS=N logs the GPU time a frame (the core's command buffers, timestamp queries) every N
// seconds of frames at 60 a second.
static void PerfTick()
{
  static int s_seconds = -1;
  static u32 s_frames = 0;
  static double s_total_ms = 0.0;
  static u32 s_total_frames = 0;
  if (s_seconds < 0)
  {
    const char* env = std::getenv("PSXR_PERF_SECONDS");
    s_seconds = env ? std::max(StringUtil::FromChars<int>(env).value_or(0), 0) : 0;
    if (s_seconds > 0 && g_gpu_device && !g_gpu_device->SetGPUTimingEnabled(true))
    {
      WARNING_LOG("PSXR_PERF_SECONDS: no GPU timing on this device");
      s_seconds = 0;
    }
  }
  if (s_seconds == 0 || !g_gpu_device)
    return;
  if (++s_frames < static_cast<u32>(s_seconds) * 60u)
    return;
  const float ms = g_gpu_device->GetAndResetAccumulatedGPUTime();
  s_total_ms += ms;
  s_total_frames += s_frames;
  INFO_LOG("[psxr-perf] GPU {:.3f} ms a frame over {} frames (all so far {:.3f})", ms / static_cast<float>(s_frames),
           s_frames, s_total_ms / static_cast<double>(s_total_frames));
  s_frames = 0;
}

static void OutputAudio()
{
  AudioStream* stream = SPU::GetOutputStream();
  if (!stream || !s_core.audio_batch)
    return;

  static constexpr u32 MAX_FRAMES = 4096;
  s_core.audio_buffer.resize(MAX_FRAMES * AudioStream::NUM_INPUT_CHANNELS);
  u32 frames;
  while ((frames = stream->ReadBufferedFrames(s_core.audio_buffer.data(), MAX_FRAMES)) > 0)
    s_core.audio_batch(s_core.audio_buffer.data(), frames);
}

//////////////////////////////////////////////////////////////////////////
// libretro API
//////////////////////////////////////////////////////////////////////////

#ifdef _WIN32
#define RETRO_EXPORT extern "C" __declspec(dllexport)
#else
#define RETRO_EXPORT extern "C" __attribute__((visibility("default")))
#endif

RETRO_EXPORT unsigned retro_api_version(void)
{
  return RETRO_API_VERSION;
}

// PSXR next-memory: the preload's memory check is the host's (psxr_libretro_memory.h)
static bool PreloadShouldStop(u32 loaded, u32 total, u64 bytes)
{
  retro_psxr_preload_check c = {loaded, total, bytes, false, false};
  return s_core.environment && s_core.environment(RETRO_ENVIRONMENT_PSXR_PRELOAD_CHECK, &c) && c.stop;
}
static void PreloadStopped(u32 loaded, u32 total, u64 bytes)
{
  retro_psxr_preload_check c = {loaded, total, bytes, true, false};
  if (s_core.environment)
    s_core.environment(RETRO_ENVIRONMENT_PSXR_PRELOAD_CHECK, &c);
}

RETRO_EXPORT void retro_set_environment(retro_environment_t cb)
{
  s_core.environment = cb;
  // PSXR next-memory: only with a host that answers the check
  const bool memory_check = cb(RETRO_ENVIRONMENT_PSXR_PRELOAD_CHECK, nullptr);
  TextureReplacements::g_psxr_preload_should_stop = memory_check ? PreloadShouldStop : nullptr;
  TextureReplacements::g_psxr_preload_stopped = memory_check ? PreloadStopped : nullptr;

  retro_log_callback log = {};
  if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log))
    s_core.log = log.log;

  // PSXR Immersive (ps1-immersive lane): its options after the core's own.
  static std::vector<retro_variable> variables;
  variables.assign(std::begin(s_core_variables), std::end(s_core_variables) - 1);
  PSXRImmersive::AppendVariables(variables);
  PSXRLayers::AppendVariables(variables); // PSXR layers (ps1-layers lane)
  variables.push_back({nullptr, nullptr});
  cb(RETRO_ENVIRONMENT_SET_VARIABLES, variables.data());
}

RETRO_EXPORT void retro_set_video_refresh(retro_video_refresh_t cb)
{
  s_core.video_refresh = cb;
}

RETRO_EXPORT void retro_set_audio_sample(retro_audio_sample_t cb)
{
}

RETRO_EXPORT void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb)
{
  s_core.audio_batch = cb;
}

RETRO_EXPORT void retro_set_input_poll(retro_input_poll_t cb)
{
  s_core.input_poll = cb;
}

RETRO_EXPORT void retro_set_input_state(retro_input_state_t cb)
{
  s_core.input_state = cb;
}

RETRO_EXPORT void retro_get_system_info(retro_system_info* info)
{
  std::memset(info, 0, sizeof(*info));
  info->library_name = CORE_NAME;
  info->library_version = "0.1.0";
  info->valid_extensions = "cue|chd|m3u|bin|img|iso|ecm|mds|pbp|exe|psexe|psf";
  info->need_fullpath = true;
  info->block_extract = false;
}

RETRO_EXPORT void retro_get_system_av_info(retro_system_av_info* info)
{
  std::memset(info, 0, sizeof(*info));
  const u32 scale = std::max<u32>(g_settings.gpu_resolution_scale, 1u);
  info->geometry.base_width = 320 * scale;
  info->geometry.base_height = 240 * scale;
  info->geometry.max_width = 1024 * scale;
  info->geometry.max_height = 512 * scale;
  info->geometry.aspect_ratio = (g_gpu && System::IsValid()) ? g_gpu->ComputeDisplayAspectRatio() : (4.0f / 3.0f);
  info->timing.fps = System::IsValid() ? System::GetThrottleFrequency() : 59.94;
  info->timing.sample_rate = AUDIO_SAMPLE_RATE;
}

RETRO_EXPORT void retro_init(void)
{
  if (s_core.log)
    Log::RegisterCallback(LibretroLogCallback, nullptr);
  else
    Log::SetConsoleOutputParams(true);
  Log::SetLogLevel(LOGLEVEL_INFO);

  const char* dir = nullptr;
  if (s_core.environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &dir) && dir)
    s_core.system_directory = dir;
  dir = nullptr;
  if (s_core.environment(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &dir) && dir)
    s_core.save_directory = dir;

  InitializeConfig();

  Error error;
  if (!System::Internal::PerformEarlyHardwareChecks(&error) || !System::Internal::ProcessStartup(&error) ||
      !System::Internal::CPUThreadInitialize(&error))
  {
    ERROR_LOG("Core startup failed: {}", error.GetDescription());
    return;
  }

  s_core.process_started = true;
}

RETRO_EXPORT void retro_deinit(void)
{
  if (s_core.process_started)
  {
    System::Internal::CPUThreadShutdown();
    System::Internal::ProcessShutdown();
    s_core.process_started = false;
  }
  // PSXR: the fastmem handlers (SIGSEGV, and SIGBUS on arm64) go back to what was there before: the host's, as the
  // next core in the same process expects.
  PageFaultHandler::Uninstall();

  // The base settings layer stays registered (DuckStation can't unset it); retro_init replaces it.
  Log::UnregisterCallback(LibretroLogCallback, nullptr);
}

RETRO_EXPORT void retro_set_controller_port_device(unsigned port, unsigned device)
{
}

RETRO_EXPORT void retro_reset(void)
{
  if (System::IsValid())
    System::ResetSystem();
  PSXRImmersive::Reset(s_core.environment); // PSXR Immersive: the BIOS logo again
  PSXRStereo::GetStatus().boot_grace = PSXRStereo::kHas3DBootGrace; // has_3d: nor does the logo count
}

namespace PSXRCheats {
static void Install();
} // namespace PSXRCheats

RETRO_EXPORT void retro_run(void)
{
  bool updated = false;
  if (s_core.environment(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated)
  {
    if (ApplyCoreOptions())
      System::ApplySettings(false);
    PSXRImmersive::ApplyOptions(s_core.environment); // PSXR Immersive
    PSXRLayers::ApplyOptions(s_core.environment);    // PSXR layers (ps1-layers lane)
  }

  if (!System::IsValid())
  {
    s_core.video_refresh(nullptr, 0, 0, 0);
    return;
  }

  s_core.input_poll();
  UpdateInput();
  if (PSXRFoveation::FrontendCan())
    AskFoveation(); // PSXR foveation: this frame's rings and centres

  PSXRCheats::Install(); // PSXR cheats: after a boot or a game change, the frontend's codes again
  {
    // Window Parallax: where the head is, for the next game picture (GPU_HW::PSXRBeginFrame).
    float head = 0.0f;
    const bool have = s_window_parallax && s_core.environment(RETRO_ENVIRONMENT_PSXR_GET_HEAD_OFFSET, &head);
    PSXRStereo::GetConfig().head = (have && std::isfinite(head)) ? std::clamp(head, -1.0f, 1.0f) : 0.0f;
  }
  PSXRImmersive::BeforeFrame(s_core.environment); // PSXR Immersive: head pose for this frame
  System::ExecuteFrame();

  PresentFrame();
  PerfTick();
  PSXRDisc::AfterFrame();
  // PSXR Immersive: psxr_ps1_immersive_ok, the camera shape (the views went with the frame)
  PSXRImmersive::AfterFrame(s_core.environment);
  OutputAudio();
}

// A libretro state is DuckStation's raw state behind PSXR's disc header (which disc of an .m3u, tray open or shut):
// the raw state has no media, its file header does (PSXRDisc).
RETRO_EXPORT size_t retro_serialize_size(void)
{
  const size_t raw = System::GetMaxRawStateSize();
  return raw ? (PSXRDisc::StateHeaderSize() + raw) : 0;
}

RETRO_EXPORT bool retro_serialize(void* data, size_t size)
{
  Error error;
  size_t written = 0;
  const size_t header = PSXRDisc::StateHeaderSize();
  if (size < header)
    return false;
  PSXRDisc::WriteStateHeader(static_cast<u8*>(data));
  if (!System::SaveRawState(std::span<u8>(static_cast<u8*>(data) + header, size - header), &written, &error))
  {
    ERROR_LOG("retro_serialize failed: {}", error.GetDescription());
    return false;
  }

  return true;
}

RETRO_EXPORT bool retro_unserialize(const void* data, size_t size)
{
  Error error;
  // The state's disc first (DoState restores the drive around it); a state without the header loads as it is.
  const size_t skip = PSXRDisc::ReadStateHeader(static_cast<const u8*>(data), size);
  if (!System::LoadRawState(std::span<const u8>(static_cast<const u8*>(data) + skip, size - skip), &error))
  {
    ERROR_LOG("retro_unserialize failed: {}", error.GetDescription());
    return false;
  }
  PSXRImmersive::OnStateLoaded(); // PSXR Immersive
  PSXRDisc::OnStateLoaded();      // PSXR disc control: the state's disc is in
  PSXRStereo::GetStatus().boot_grace = 0;

  return true;
}

// PSXR cheats: the frontend's codes (libretro's GameShark lines, "80012345 0001", several joined by '+' or on
// lines of their own) kept here by index, and put into the System's cheat list whenever they changed or the System
// made a new list (a boot or a game change drops it). DuckStation applies the list at each frame's end.
namespace PSXRCheats {
struct Entry
{
  bool enabled = false;
  std::string code;
};
static std::vector<Entry> s_entries;
static bool s_dirty = false;
static CheatList* s_installed = nullptr; // the list this core put into the System

// One libretro code into a GameShark CheatCode; false if no line of it parses.
static bool Parse(const std::string& code, u32 index, CheatCode* cc)
{
  cc->description = fmt::format("libretro {}", index);
  cc->type = CheatCode::Type::Gameshark;
  cc->activation = CheatCode::Activation::EndFrame;
  cc->enabled = true;
  std::string joined;
  for (char ch : code)
    joined += (ch == '\n' || ch == '\r') ? '+' : ch;
  // ParseLibretroCheat reads "address value" pairs with ' ', '-', ':' or '+' between: no empty pieces.
  std::string clean;
  for (char ch : joined)
  {
    if ((ch == '+' || ch == ' ') && (clean.empty() || clean.back() == '+' || clean.back() == ' '))
      continue;
    clean += ch;
  }
  while (!clean.empty() && (clean.back() == '+' || clean.back() == ' '))
    clean.pop_back();
  return !clean.empty() && CheatList::ParseLibretroCheat(cc, clean.c_str());
}

static void Install()
{
  if (!System::IsValid())
    return;
  if (!s_dirty && (s_installed == nullptr || System::GetCheatList() == s_installed))
    return;
  s_dirty = false;
  auto list = std::make_unique<CheatList>();
  for (u32 i = 0; i < static_cast<u32>(s_entries.size()); i++)
  {
    const Entry& e = s_entries[i];
    CheatCode cc;
    if (!e.enabled || e.code.empty())
      continue;
    if (!Parse(e.code, i, &cc))
    {
      WARNING_LOG("PSXR cheats: code {} is no GameShark code: '{}'", i, e.code);
      continue;
    }
    list->AddCode(std::move(cc));
  }
  const u32 count = list->GetCodeCount();
  if (count == 0)
  {
    if (s_installed && System::GetCheatList() == s_installed)
      System::SetCheatList(nullptr);
    s_installed = nullptr;
    return;
  }
  s_installed = list.get();
  System::SetCheatList(std::move(list));
  INFO_LOG("PSXR cheats: {} code(s) on", count);
}
} // namespace PSXRCheats

RETRO_EXPORT void retro_cheat_reset(void)
{
  PSXRCheats::s_entries.clear();
  PSXRCheats::s_dirty = true;
  PSXRCheats::Install();
}

RETRO_EXPORT void retro_cheat_set(unsigned index, bool enabled, const char* code)
{
  if (index >= 4096)
    return;
  if (PSXRCheats::s_entries.size() <= index)
    PSXRCheats::s_entries.resize(index + 1);
  PSXRCheats::s_entries[index] = {enabled, code ? std::string(code) : std::string()};
  PSXRCheats::s_dirty = true;
  PSXRCheats::Install();
}

RETRO_EXPORT bool retro_load_game(const retro_game_info* game)
{
  if (!s_core.process_started || !game || !game->path)
    return false;

  // The disc must open now: the system boots later (context_reset), and a boot that fails there leaves the frontend
  // showing black. A broken .m3u (an entry that doesn't resolve), a missing or bad image: no game, and the reason.
  std::unique_ptr<CDImage> disc;
  {
    Error error;
    const char* path = game->path;
    const bool program = System::IsExeFileName(path) || System::IsPsfFileName(path);
    if (program ? !FileSystem::FileExists(path) : !(disc = CDImage::Open(path, false, &error)))
    {
      ERROR_LOG("Can't load '{}': {}", path, program ? "the file doesn't exist" : error.GetDescription());
      return false;
    }
  }

  s_core.game_path = game->path;
  PSXRDisc::OnLoadGame(s_core.environment, s_core.game_path, std::move(disc)); // the discs of an .m3u

  retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
  s_core.environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format);

  if (ApplyCoreOptions())
    System::ApplySettings(false);
  PSXRImmersive::Reset(s_core.environment);                            // PSXR Immersive
  PSXRStereo::GetStatus().boot_grace = PSXRStereo::kHas3DBootGrace;    // has_3d: not during the BIOS logo
  PSXRStereo::GetStatus().has_3d = false;                              // nor from the game before
  PSXRStereo::GetStatus().known_3d = false;
  PSXRImmersive::ApplyOptions(s_core.environment);
  PSXRLayers::ApplyOptions(s_core.environment); // PSXR layers (ps1-layers lane)

  // PSXR foveation: asked once before the device is made (the frontend makes it after this). No: nothing is set up
  // and it isn't asked again.
  PSXRFoveation::SetFrame({});
  PSXRFoveation::ForgetPictures();
  PSXRFoveation::SetFrontendCan(AskFoveation());
  INFO_LOG("Foveation: the host {}", PSXRFoveation::FrontendCan() ? "can foveate" : "can't foveate (off)");

  // Vulkan only, and only through negotiation v2 (the frontend makes the device for both).
  retro_hw_render_context_negotiation_interface support = {RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN, 0};
  if (!s_core.environment(RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT, &support) ||
      support.interface_version < 2)
  {
    ERROR_LOG("Frontend does not support Vulkan context negotiation v2");
    return false;
  }

  s_core.hw_render = {};
  s_core.hw_render.context_type = RETRO_HW_CONTEXT_VULKAN;
  s_core.hw_render.version_major = VK_API_VERSION_1_1;
  s_core.hw_render.context_reset = HWContextReset;
  s_core.hw_render.context_destroy = HWContextDestroy;
  if (!s_core.environment(RETRO_ENVIRONMENT_SET_HW_RENDER, &s_core.hw_render) ||
      !s_core.environment(RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE,
                          const_cast<retro_hw_render_context_negotiation_interface_vulkan*>(&s_vulkan_negotiation)))
  {
    ERROR_LOG("Frontend rejected the Vulkan HW render context");
    return false;
  }

  // The system boots in context_reset, once the frontend has made the device.
  return true;
}

RETRO_EXPORT bool retro_load_game_special(unsigned game_type, const retro_game_info* info, size_t num_info)
{
  return false;
}

RETRO_EXPORT void retro_unload_game(void)
{
  if (System::IsValid())
    System::ShutdownSystem(false);
  PSXRCheats::s_entries.clear(); // the System's list went with it
  PSXRCheats::s_installed = nullptr;
  PSXRCheats::s_dirty = false;
  s_core.booted = false;
  s_core.game_path.clear();
  if (s_core.views_sent)
    SendViews(false, false, 0, 0); // back to a flat frame
  s_core.poses_refused = false;
  s_core.geometry_width = s_core.geometry_height = 0;
  s_core.geometry_aspect = 0.0f;
  s_core.depth_refused = false;
  s_core.has_3d_sent = -1;
  s_core.known_3d_sent = -1;
  s_core.pad_mode_sent = nullptr;
  s_core.analog_held = false;
  PSXRStereo::GetStatus() = {};
  PSXRImmersive::Reset(s_core.environment); // PSXR Immersive
  PSXRLayers::Reset();                      // PSXR layers (ps1-layers lane)
  PSXRDisc::Reset();
}

RETRO_EXPORT unsigned retro_get_region(void)
{
  return (System::IsValid() && System::GetRegion() == ConsoleRegion::PAL) ? RETRO_REGION_PAL : RETRO_REGION_NTSC;
}

// PSXR: the PS1's main RAM for the frontend (cheat search, RAM watches, achievements) and its
// scratchpad (achievements); nothing else is exposed.
RETRO_EXPORT void* retro_get_memory_data(unsigned id)
{
  if (id == PSXR_MEMORY_SCRATCHPAD && System::IsValid())
    return CPU::g_state.scratchpad.data();
  return (id == RETRO_MEMORY_SYSTEM_RAM && System::IsValid()) ? Bus::g_ram : nullptr;
}

RETRO_EXPORT size_t retro_get_memory_size(unsigned id)
{
  if (id == PSXR_MEMORY_SCRATCHPAD && System::IsValid())
    return CPU::g_state.scratchpad.size();
  return (id == RETRO_MEMORY_SYSTEM_RAM && System::IsValid()) ? Bus::g_ram_size : 0;
}

//////////////////////////////////////////////////////////////////////////
// Host interface (after duckstation-regtest's host)
//////////////////////////////////////////////////////////////////////////

void Host::ReportFatalError(std::string_view title, std::string_view message)
{
  ERROR_LOG("ReportFatalError: {}: {}", title, message);
  abort();
}

void Host::ReportErrorAsync(std::string_view title, std::string_view message)
{
  if (!title.empty() && !message.empty())
    ERROR_LOG("ReportErrorAsync: {}: {}", title, message);
  else if (!message.empty())
    ERROR_LOG("ReportErrorAsync: {}", message);
}

bool Host::ConfirmMessage(std::string_view title, std::string_view message)
{
  if (!title.empty() && !message.empty())
    ERROR_LOG("ConfirmMessage: {}: {}", title, message);
  else if (!message.empty())
    ERROR_LOG("ConfirmMessage: {}", message);

  return true;
}

void Host::ReportDebuggerMessage(std::string_view message)
{
  ERROR_LOG("ReportDebuggerMessage: {}", message);
}

std::span<const std::pair<const char*, const char*>> Host::GetAvailableLanguageList()
{
  return {};
}

bool Host::ChangeLanguage(const char* new_language)
{
  return false;
}

s32 Host::Internal::GetTranslatedStringImpl(std::string_view context, std::string_view msg, char* tbuf,
                                            size_t tbuf_space)
{
  if (msg.size() > tbuf_space)
    return -1;
  else if (msg.empty())
    return 0;

  std::memcpy(tbuf, msg.data(), msg.size());
  return static_cast<s32>(msg.size());
}

std::string Host::TranslatePluralToString(const char* context, const char* msg, const char* disambiguation, int count)
{
  TinyString count_str = TinyString::from_format("{}", count);

  std::string ret(msg);
  for (;;)
  {
    std::string::size_type pos = ret.find("%n");
    if (pos == std::string::npos)
      break;

    ret.replace(pos, pos + 2, count_str.view());
  }

  return ret;
}

SmallString Host::TranslatePluralToSmallString(const char* context, const char* msg, const char* disambiguation,
                                               int count)
{
  SmallString ret(msg);
  ret.replace("%n", TinyString::from_format("{}", count));
  return ret;
}

void Host::LoadSettings(SettingsInterface& si, std::unique_lock<std::mutex>& lock)
{
}

void Host::CheckForSettingsChanges(const Settings& old_settings)
{
}

void Host::CommitBaseSettingChanges()
{
}

bool Host::ResourceFileExists(std::string_view filename, bool allow_override)
{
  const std::string path(Path::Combine(EmuFolders::Resources, filename));
  return FileSystem::FileExists(path.c_str());
}

std::optional<DynamicHeapArray<u8>> Host::ReadResourceFile(std::string_view filename, bool allow_override)
{
  const std::string path(Path::Combine(EmuFolders::Resources, filename));
  std::optional<DynamicHeapArray<u8>> ret(FileSystem::ReadBinaryFile(path.c_str()));
  if (!ret.has_value())
    ERROR_LOG("Failed to read resource file '{}'", filename);
  return ret;
}

std::optional<std::string> Host::ReadResourceFileToString(std::string_view filename, bool allow_override)
{
  const std::string path(Path::Combine(EmuFolders::Resources, filename));
  std::optional<std::string> ret(FileSystem::ReadFileToString(path.c_str()));
  if (!ret.has_value())
    ERROR_LOG("Failed to read resource file to string '{}'", filename);
  return ret;
}

std::optional<std::time_t> Host::GetResourceFileTimestamp(std::string_view filename, bool allow_override)
{
  const std::string path(Path::Combine(EmuFolders::Resources, filename));
  FILESYSTEM_STAT_DATA sd;
  if (!FileSystem::StatFile(path.c_str(), &sd))
  {
    ERROR_LOG("Failed to stat resource file '{}'", filename);
    return std::nullopt;
  }

  return sd.ModificationTime;
}

void Host::OnSystemStarting()
{
}

void Host::OnSystemStarted()
{
}

void Host::OnSystemDestroyed()
{
}

void Host::OnSystemPaused()
{
}

void Host::OnSystemResumed()
{
}

void Host::OnIdleStateChanged()
{
}

void Host::OnPerformanceCountersUpdated()
{
}

void Host::OnGameChanged(const std::string& disc_path, const std::string& game_serial, const std::string& game_name)
{
  INFO_LOG("Game: {} ({}) from {}", game_name, game_serial, disc_path);
}

void Host::OnMediaCaptureStarted()
{
}

void Host::OnMediaCaptureStopped()
{
}

void Host::PumpMessagesOnCPUThread()
{
  // Called at the end of every emulated frame: hand control back to retro_run.
  System::InterruptExecution();
}

void Host::RunOnCPUThread(std::function<void()> function, bool block /* = false */)
{
  // retro_run is the CPU thread.
  function();
}

void Host::RequestResizeHostDisplay(s32 width, s32 height)
{
}

void Host::RequestExitApplication(bool save_state_if_running)
{
}

void Host::RequestExitBigPicture()
{
}

void Host::RequestSystemShutdown(bool allow_confirm, bool save_state)
{
}

bool Host::IsFullscreen()
{
  return false;
}

void Host::SetFullscreen(bool enabled)
{
}

std::optional<WindowInfo> Host::AcquireRenderWindow(bool recreate_window)
{
  WindowInfo wi;
  wi.SetSurfaceless();
  return wi;
}

void Host::ReleaseRenderWindow()
{
}

void Host::FrameDone()
{
}

void Host::OpenURL(std::string_view url)
{
}

bool Host::CopyTextToClipboard(std::string_view text)
{
  return false;
}

void Host::SetMouseMode(bool relative, bool hide_cursor)
{
}

void Host::OnAchievementsLoginRequested(Achievements::LoginRequestReason reason)
{
}

void Host::OnAchievementsLoginSuccess(const char* username, u32 points, u32 sc_points, u32 unread_messages)
{
}

void Host::OnAchievementsRefreshed()
{
}

void Host::OnAchievementsHardcoreModeChanged(bool enabled)
{
}

void Host::OnCoverDownloaderOpenRequested()
{
}

bool Host::ShouldPreferHostFileSelector()
{
  return false;
}

void Host::OpenHostFileSelectorAsync(std::string_view title, bool select_directory, FileSelectorCallback callback,
                                     FileSelectorFilters filters /* = FileSelectorFilters() */,
                                     std::string_view initial_directory /* = std::string_view() */)
{
  callback(std::string());
}

std::optional<u32> InputManager::ConvertHostKeyboardStringToCode(std::string_view str)
{
  return std::nullopt;
}

std::optional<std::string> InputManager::ConvertHostKeyboardCodeToString(u32 code)
{
  return std::nullopt;
}

const char* InputManager::ConvertHostKeyboardCodeToIcon(u32 code)
{
  return nullptr;
}

void Host::AddFixedInputBindings(SettingsInterface& si)
{
}

void Host::OnInputDeviceConnected(std::string_view identifier, std::string_view device_name)
{
}

void Host::OnInputDeviceDisconnected(InputBindingKey key, std::string_view identifier)
{
}

std::optional<WindowInfo> Host::GetTopLevelWindowInfo()
{
  return std::nullopt;
}

void Host::RefreshGameListAsync(bool invalidate_cache)
{
}

void Host::CancelGameListRefresh()
{
}

BEGIN_HOTKEY_LIST(g_host_hotkeys)
END_HOTKEY_LIST()
