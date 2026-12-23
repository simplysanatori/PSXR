// SPDX-FileCopyrightText: 2019-2024 Connor McLaughlin <stenzek@gmail.com>
// SPDX-License-Identifier: (GPL-3.0 OR CC-BY-NC-ND-4.0)

#pragma once

#include "types.h"

#include "util/gpu_texture.h"
#include "util/image.h"

#include <string>
#include <vector>

namespace TextureReplacements {

/// PSXR: a picture's texels, or a compressed one's blocks as the GPU takes them (psxr_ktx.h).
class ReplacementImage
{
public:
  ReplacementImage() = default;
  explicit ReplacementImage(RGBA8Image image)
    : m_width(image.GetWidth()), m_height(image.GetHeight()), m_pitch(image.GetPitch()), m_pixels(image.TakePixels())
  {
  }
  ReplacementImage(u32 width, u32 height, u32 pitch, std::vector<u32> blocks)
    : m_format(GPUTexture::Format::ASTC4x4), m_width(width), m_height(height), m_pitch(pitch), m_pixels(std::move(blocks))
  {
  }

  GPUTexture::Format GetFormat() const { return m_format; }
  u32 GetWidth() const { return m_width; }
  u32 GetHeight() const { return m_height; }
  u32 GetPitch() const { return m_pitch; }
  const u32* GetPixels() const { return m_pixels.data(); }
  size_t GetSize() const { return m_pixels.size() * sizeof(u32); }

private:
  GPUTexture::Format m_format = GPUTexture::Format::RGBA8;
  u32 m_width = 0;
  u32 m_height = 0;
  u32 m_pitch = 0;
  std::vector<u32> m_pixels;
};

enum class ReplacmentType
{
  VRAMWrite,
};

void SetGameID(std::string game_id);

void Reload();

const ReplacementImage* GetVRAMReplacement(u32 width, u32 height, const void* pixels);
void DumpVRAMWrite(u32 width, u32 height, const void* pixels);

void Shutdown();

/// PSXR next-memory: asked every 8 textures or 64 MiB a preload loads (Azahar VR's preload stop):
/// true stops it, what it loaded goes and the rest loads as it's drawn. Set by the PSXR libretro
/// core; null: a preload runs to its end.
extern bool (*g_psxr_preload_should_stop)(u32 loaded, u32 total, u64 bytes);
/// Then called once, after the drop (the player is told).
extern void (*g_psxr_preload_stopped)(u32 loaded, u32 total, u64 bytes);

} // namespace TextureReplacements
