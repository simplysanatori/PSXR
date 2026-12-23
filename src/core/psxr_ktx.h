// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: a compressed replacement texture, as Optimize for Frame writes it for the PS1 (the frontend's
// src/vr_shared/core/custom_tex/ktx_encode.cpp): KTX 1, little-endian, one 2D picture in ASTC 4x4 LDR, its rows
// top first (KTXorientation S=r,T=d), the full size first and maybe smaller levels after it, which the PS1 has no
// use for. A pack is a download, so every size is checked against the file before anything is allocated.
// Standard library only.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>

namespace PSXRKtx {

constexpr std::size_t HEADER_SIZE = 64;
constexpr std::uint32_t MAX_DIMENSION = 16384; ///< the converter's
constexpr std::uint32_t MAX_KEY_VALUE_BYTES = 65536;
constexpr std::uint32_t BLOCK_SIZE = 4;
constexpr std::uint32_t BLOCK_BYTES = 16;

struct Picture
{
  const char* error = nullptr; ///< null: good
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t pitch = 0;                ///< bytes in a row of blocks
  std::span<const std::uint8_t> blocks{}; ///< the full size's, in the file's bytes
};

inline std::uint32_t Read32(std::span<const std::uint8_t> file, std::size_t at)
{
  return file[at] | (static_cast<std::uint32_t>(file[at + 1]) << 8) | (static_cast<std::uint32_t>(file[at + 2]) << 16) |
         (static_cast<std::uint32_t>(file[at + 3]) << 24);
}

/// One KTXorientation that says "S=r,T=d", every entry inside the block.
inline bool RowsTopFirst(std::span<const std::uint8_t> data)
{
  constexpr std::string_view key("KTXorientation\0", 15), value("S=r,T=d");
  bool found = false;
  for (std::size_t at = 0; at < data.size();)
  {
    if (data.size() - at < 4)
      return false;
    const std::size_t size = Read32(data, at);
    at += 4;
    if (size == 0 || size > data.size() - at)
      return false;
    const std::string_view entry(reinterpret_cast<const char*>(data.data()) + at, size);
    if (entry.starts_with(key))
    {
      std::string_view said = entry.substr(key.size());
      if (!said.empty() && said.back() == '\0')
        said.remove_suffix(1);
      if (found || said != value)
        return false;
      found = true;
    }
    at += std::min((size + 3) & ~static_cast<std::size_t>(3), data.size() - at);
  }
  return found;
}

inline Picture Parse(std::span<const std::uint8_t> file)
{
  static constexpr std::uint8_t identifier[12] = {0xAB, 'K', 'T', 'X', ' ', '1', '1', 0xBB, '\r', '\n', 0x1A, '\n'};
  const auto no = [](const char* why) { return Picture{why}; };

  if (file.size() < HEADER_SIZE || std::memcmp(file.data(), identifier, sizeof(identifier)) != 0)
    return no("not a KTX 1 file");
  if (Read32(file, 12) != 0x04030201)
    return no("big-endian");
  // glType, glTypeSize, glFormat: compressed; GL_COMPRESSED_RGBA_ASTC_4x4_KHR over GL_RGBA
  if (Read32(file, 16) != 0 || Read32(file, 20) != 1 || Read32(file, 24) != 0 || Read32(file, 28) != 0x93B0 ||
      Read32(file, 32) != 0x1908)
    return no("not ASTC 4x4");
  if (Read32(file, 44) != 0 || Read32(file, 48) != 0 || Read32(file, 52) != 1)
    return no("not one 2D picture");

  Picture p;
  p.width = Read32(file, 36);
  p.height = Read32(file, 40);
  if (p.width == 0 || p.height == 0 || p.width > MAX_DIMENSION || p.height > MAX_DIMENSION)
    return no("bad size");
  std::uint32_t most_levels = 1;
  while ((std::max(p.width, p.height) >> most_levels) != 0)
    most_levels++;
  const std::uint32_t levels = Read32(file, 56);
  if (levels == 0 || levels > most_levels)
    return no("bad level count");
  const std::uint32_t key_value_bytes = Read32(file, 60);
  if (key_value_bytes > MAX_KEY_VALUE_BYTES || key_value_bytes > file.size() - HEADER_SIZE)
    return no("bad key/value data");
  if (!RowsTopFirst(file.subspan(HEADER_SIZE, key_value_bytes)))
    return no("rows not top first");

  std::size_t at = HEADER_SIZE + key_value_bytes;
  for (std::uint32_t level = 0; level < levels; level++)
  {
    // (16384 a side at most: 16 MiB of blocks times 16, no overflow in 32 bits)
    const std::uint32_t width = std::max(p.width >> level, 1u), height = std::max(p.height >> level, 1u);
    const std::uint32_t pitch = ((width + BLOCK_SIZE - 1) / BLOCK_SIZE) * BLOCK_BYTES;
    const std::uint32_t size = pitch * ((height + BLOCK_SIZE - 1) / BLOCK_SIZE);
    if (file.size() - at < 4 || Read32(file, at) != size)
      return no("bad level size");
    at += 4;
    if (file.size() - at < size)
      return no("cut off");
    if (level == 0)
    {
      p.pitch = pitch;
      p.blocks = file.subspan(at, size);
    }
    at += size;
  }
  if (at != file.size())
    return no("more in it than its levels");
  return p;
}

} // namespace PSXRKtx
