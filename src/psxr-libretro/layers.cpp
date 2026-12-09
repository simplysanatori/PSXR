// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

#include "layers.h"

#include "core/gpu.h"
#include "core/psxr_stereo.h"
#include "core/system.h"

// DuckStation's Vulkan loader before libretro_vulkan.h (which pulls in vulkan.h).
#include "util/vulkan_device.h"
#include "util/vulkan_loader.h"
#include "util/vulkan_texture.h"

#include "psxr_libretro_layers.h"

#include "common/log.h"
#include "common/small_string.h"
#include "common/timer.h"

#include <cstdlib>
#include <cstring>
#include <memory>

Log_SetChannel(PSXRLayers);

namespace PSXRLayers {
namespace {

std::unique_ptr<GPUTexture> s_array; // 8 layers, RGBA8 sRGB, the shown frame's size or bigger
bool s_refused = false;              // the frontend said no: not again this session
bool s_logged_first = false;
unsigned long long s_serial = 0;
u32 s_sent = 0;
// Split cost on the CPU side (recording), for the log.
double s_record_ms = 0.0;
u32 s_last_changes = 0, s_last_frames = 0;

bool EnsureArray(u32 width, u32 height)
{
  if (s_array && s_array->GetWidth() >= width && s_array->GetHeight() >= height)
    return true;
  s_array.reset();
  // VulkanTexture directly: an sRGB format (GPUTexture::Format has none). The split copies UNORM bytes into it, which
  // is the same bytes read as sRGB (the PS1's colours are already gamma encoded).
  s_array = VulkanTexture::Create(width, height, 8, 1, 1, GPUTexture::Type::Texture, GPUTexture::Format::RGBA8,
                                  VK_FORMAT_R8G8B8A8_SRGB);
  if (!s_array)
  {
    ERROR_LOG("PSXR layers: no {}x{}x8 layer image", width, height);
    return false;
  }
  INFO_LOG("PSXR layers: layer image {}x{}, 8 layers", width, height);
  return true;
}

} // namespace

void AppendVariables(std::vector<retro_variable>& vars)
{
  // The frontend turns it on only for a 2D game (psxr_ps1_has_3d false) and shows the Diorama.
  vars.push_back({"psxr_layers", "Diorama Layers; disabled|enabled"});
}

void ApplyOptions(retro_environment_t env)
{
  retro_variable var = {"psxr_layers", nullptr};
  const bool on = env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && std::strcmp(var.value, "enabled") == 0;
  PSXRStereo::Config& cfg = PSXRStereo::GetConfig();
  if (cfg.layers != on)
    INFO_LOG("psxr_layers {}", on ? "enabled" : "disabled");
  cfg.layers = on;
}

void AfterPresent(retro_environment_t env, GPUTexture* shown)
{
  if (!PSXRStereo::GetConfig().layers || s_refused || !shown || !g_gpu || !g_gpu->IsHardwareRenderer() ||
      PSXRStereo::GetStatus().has_3d)
  {
    return;
  }
  if (!EnsureArray(shown->GetWidth(), shown->GetHeight()))
    return;

  Common::Timer timer;
  PSXRStereo::LayerStack stack;
  if (!g_gpu->PSXRRenderLayers(shown, s_array.get(), &stack))
    return;

  // On the shared queue before the call; the frontend reads it before our next frame writes it again.
  VulkanTexture* const vtex = static_cast<VulkanTexture*>(s_array.get());
  VulkanTexture* const submit[1] = {vtex};
  VulkanDevice::GetInstance().SubmitTexturesForExternalUse(submit, 1, false);
  s_record_ms += timer.GetTimeMilliseconds();

  static retro_vulkan_image image;
  image = {};
  image.image_view = vtex->GetView(); // the first layer's view; the frontend makes its own from create_info
  image.image_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  image.create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  image.create_info.image = vtex->GetImage();
  image.create_info.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  image.create_info.format = VK_FORMAT_R8G8B8A8_SRGB;
  image.create_info.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                  VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
  image.create_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, stack.count};

  static retro_psxr_layer layers[8];
  for (u32 i = 0; i < stack.count; i++)
    layers[i] = {stack.id[i], stack.depth[i], stack.flags[i]};

  retro_psxr_layers out = {};
  out.version = 1;
  out.image = &image;
  out.count = stack.count;
  out.layers = layers;
  out.serial = ++s_serial;
  if (!env(RETRO_ENVIRONMENT_PSXR_SET_LAYERS, &out))
  {
    INFO_LOG("PSXR layers: the frontend takes no layers: not sending them again this session");
    s_refused = true;
    return;
  }

  s_sent++;
  if (!s_logged_first)
  {
    s_logged_first = true;
    INFO_LOG("PSXR layers: first frame, {} layers", stack.count);
  }
  // Every 300 presented frames (5 s): what the buckets did.
  if ((s_sent % 300) == 0)
  {
    const u32 frames = stack.frames - s_last_frames;
    const u32 changes = stack.bucket_changes - s_last_changes;
    SmallString ids;
    for (u32 i = 0; i < stack.count; i++)
      ids.append_format("{}{}", i ? "," : "", stack.id[i]);
    INFO_LOG("PSXR layers: {} sent, layers [{}], {} game frames, {} bucket changes ({:.2f}/s), {} settle changes in "
             "all, {} groups live, {} draws, {} no claim, record {:.3f} ms a frame",
             s_sent, ids, frames, changes, changes * 60.0 / 300.0, stack.settle_changes,
             stack.groups_live, stack.draws, stack.no_claim, s_record_ms / 300.0);
    s_last_frames = stack.frames;
    s_last_changes = stack.bucket_changes;
    s_record_ms = 0.0;
  }
}

void DestroyDeviceObjects()
{
  s_array.reset();
}

void Reset()
{
  s_refused = false;
  s_logged_first = false;
  s_sent = 0;
  s_last_changes = s_last_frames = 0;
}

} // namespace PSXRLayers
