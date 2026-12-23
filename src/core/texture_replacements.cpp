// SPDX-FileCopyrightText: 2019-2024 Connor McLaughlin <stenzek@gmail.com>
// SPDX-License-Identifier: (GPL-3.0 OR CC-BY-NC-ND-4.0)

#include "texture_replacements.h"
#include "gpu_types.h"
#include "host.h"
#include "psxr_ktx.h"
#include "psxr_texture_parts.h"
#include "settings.h"

#include "util/gpu_device.h"

#include "common/bitutils.h"
#include "common/file_system.h"
#include "common/hash_combine.h"
#include "common/log.h"
#include "common/path.h"
#include "common/string_util.h"
#include "common/timer.h"

#include "astcenc.h"
#include "fmt/format.h"
#include "xxhash.h"
#if defined(CPU_ARCH_X86) || defined(CPU_ARCH_X64)
#include "xxh_x86dispatch.h"
#endif

#include <chrono>
#include <thread>
#include <cstdlib>
#ifdef __GLIBC__
#include <malloc.h> // PSXR next-memory: malloc_trim
#endif
#include <cinttypes>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <vector>

Log_SetChannel(TextureReplacements);

namespace TextureReplacements {
namespace {
struct VRAMReplacementHash
{
  u64 low;
  u64 high;

  TinyString ToString() const;
  bool ParseString(std::string_view sv);

  bool operator<(const VRAMReplacementHash& rhs) const { return std::tie(low, high) < std::tie(rhs.low, rhs.high); }
  bool operator==(const VRAMReplacementHash& rhs) const { return low == rhs.low && high == rhs.high; }
  bool operator!=(const VRAMReplacementHash& rhs) const { return low != rhs.low || high != rhs.high; }
};

struct VRAMReplacementHashMapHash
{
  size_t operator()(const VRAMReplacementHash& hash) const;
};
} // namespace

using VRAMWriteReplacementMap = std::unordered_map<VRAMReplacementHash, std::string, VRAMReplacementHashMapHash>;
using TextureCache = std::unordered_map<std::string, ReplacementImage>;

static bool ParseReplacementFilename(const std::string& filename, VRAMReplacementHash* replacement_hash,
                                     ReplacmentType* replacement_type);

static std::string GetSourceDirectory();
static std::string GetDumpDirectory();

static VRAMReplacementHash GetVRAMWriteHash(u32 width, u32 height, const void* pixels);
static std::string GetVRAMWriteDumpFilename(u32 width, u32 height, const void* pixels);

static void FindTextures(const std::string& dir);

static const ReplacementImage* LoadTexture(const std::string& filename);
static void PreloadTextures();
static void PurgeUnreferencedTexturesFromCache();

static std::string s_game_id;

// TODO: Check the size, purge some when it gets too large.
static TextureCache s_texture_cache;

static VRAMWriteReplacementMap s_vram_write_replacements;
} // namespace TextureReplacements

size_t TextureReplacements::VRAMReplacementHashMapHash::operator()(const VRAMReplacementHash& hash) const
{
  size_t hash_hash = std::hash<u64>{}(hash.low);
  hash_combine(hash_hash, hash.high);
  return hash_hash;
}

TinyString TextureReplacements::VRAMReplacementHash::ToString() const
{
  return TinyString::from_format("{:08X}{:08X}", high, low);
}

bool TextureReplacements::VRAMReplacementHash::ParseString(std::string_view sv)
{
  if (sv.length() != 32)
    return false;

  std::optional<u64> high_value = StringUtil::FromChars<u64>(sv.substr(0, 16), 16);
  std::optional<u64> low_value = StringUtil::FromChars<u64>(sv.substr(16), 16);
  if (!high_value.has_value() || !low_value.has_value())
    return false;

  low = low_value.value();
  high = high_value.value();
  return true;
}

void TextureReplacements::SetGameID(std::string game_id)
{
  if (s_game_id == game_id)
    return;

  s_game_id = game_id;
  Reload();
}

const TextureReplacements::ReplacementImage* TextureReplacements::GetVRAMReplacement(u32 width, u32 height,
                                                                                     const void* pixels)
{
  const VRAMReplacementHash hash = GetVRAMWriteHash(width, height, pixels);

  const auto it = s_vram_write_replacements.find(hash);
  if (it == s_vram_write_replacements.end())
    return nullptr;

  return LoadTexture(it->second);
}

void TextureReplacements::DumpVRAMWrite(u32 width, u32 height, const void* pixels)
{
  const std::string filename = GetVRAMWriteDumpFilename(width, height, pixels);
  if (filename.empty())
    return;

  RGBA8Image image;
  image.SetSize(width, height);

  const u16* src_pixels = reinterpret_cast<const u16*>(pixels);

  for (u32 y = 0; y < height; y++)
  {
    for (u32 x = 0; x < width; x++)
    {
      image.SetPixel(x, y, VRAMRGBA5551ToRGBA8888(*src_pixels));
      src_pixels++;
    }
  }

  if (g_settings.texture_replacements.dump_vram_write_force_alpha_channel)
  {
    for (u32 y = 0; y < height; y++)
    {
      for (u32 x = 0; x < width; x++)
        image.SetPixel(x, y, image.GetPixel(x, y) | 0xFF000000u);
    }
  }

  INFO_LOG("Dumping {}x{} VRAM write to '{}'", width, height, Path::GetFileName(filename));
  if (!image.SaveToFile(filename.c_str())) [[unlikely]]
    ERROR_LOG("Failed to dump {}x{} VRAM write to '{}'", width, height, filename);
}

void TextureReplacements::Shutdown()
{
  s_texture_cache.clear();
  s_vram_write_replacements.clear();
  s_game_id.clear();
}

// TODO: Organize into PCSX2-style.
std::string TextureReplacements::GetSourceDirectory()
{
  return Path::Combine(EmuFolders::Textures, s_game_id);
}

std::string TextureReplacements::GetDumpDirectory()
{
  return Path::Combine(EmuFolders::Dumps, Path::Combine("textures", s_game_id));
}

TextureReplacements::VRAMReplacementHash TextureReplacements::GetVRAMWriteHash(u32 width, u32 height,
                                                                               const void* pixels)
{
  XXH128_hash_t hash = XXH3_128bits(pixels, width * height * sizeof(u16));
  return {hash.low64, hash.high64};
}

std::string TextureReplacements::GetVRAMWriteDumpFilename(u32 width, u32 height, const void* pixels)
{
  if (s_game_id.empty())
    return {};

  const VRAMReplacementHash hash = GetVRAMWriteHash(width, height, pixels);
  const std::string dump_directory(GetDumpDirectory());
  std::string filename(Path::Combine(dump_directory, fmt::format("vram-write-{}.png", hash.ToString())));

  if (FileSystem::FileExists(filename.c_str()))
    return {};

  if (!FileSystem::EnsureDirectoryExists(dump_directory.c_str(), false))
    return {};

  return filename;
}

void TextureReplacements::Reload()
{
  s_vram_write_replacements.clear();

  if (g_settings.texture_replacements.AnyReplacementsEnabled())
    FindTextures(GetSourceDirectory());

  if (g_settings.texture_replacements.preload_textures)
    PreloadTextures();

  PurgeUnreferencedTexturesFromCache();
}

void TextureReplacements::PurgeUnreferencedTexturesFromCache()
{
  TextureCache old_map = std::move(s_texture_cache);
  s_texture_cache = {};

  for (const auto& it : s_vram_write_replacements)
  {
    auto it2 = old_map.find(it.second);
    if (it2 != old_map.end())
    {
      s_texture_cache[it.second] = std::move(it2->second);
      old_map.erase(it2);
    }
  }
}

bool TextureReplacements::ParseReplacementFilename(const std::string& filename, VRAMReplacementHash* replacement_hash,
                                                   ReplacmentType* replacement_type)
{
  const std::string_view file_title = Path::GetFileTitle(filename);
  if (!file_title.starts_with("vram-write-"))
    return false;

  const std::string_view hashpart = file_title.substr(11);
  if (!replacement_hash->ParseString(hashpart))
    return false;

  const std::string_view file_extension = Path::GetExtension(filename);
  bool valid_extension = false;
  for (const char* test_extension : {"png", "jpg", "webp", "ktx"})
  {
    if (StringUtil::EqualNoCase(file_extension, test_extension))
    {
      valid_extension = true;
      break;
    }
  }

  *replacement_type = ReplacmentType::VRAMWrite;
  return valid_extension;
}

void TextureReplacements::FindTextures(const std::string& dir)
{
  FileSystem::FindResultsArray files;
  const auto find = [](const std::string& folder) {
    FileSystem::FindResultsArray found;
    FileSystem::FindFiles(folder.c_str(), "*", FILESYSTEM_FIND_FILES | FILESYSTEM_FIND_RECURSIVE, &found);
    return found;
  };
  const auto path_of = [](const FILESYSTEM_FIND_DATA& fd) { return std::string_view(fd.FileName); };

  // PSXR: several packs of the game on (the VR menu's Enabled Textures): all of their files, the higher pack's first.
  if (const PsxrTextureParts::Packs packs = PsxrTextureParts::Packs::Read(dir); !packs.Empty())
  {
    files = packs.Files<FILESYSTEM_FIND_DATA>(find, path_of);
    INFO_LOG("Replacement textures: {} packs on, {} files, {} on top", packs.All().size(), files.size(),
             packs.All()[0].dir);
  }
  else
  {
    files = find(dir);

    // PSXR: the first file of a hash wins (below), so in one order on every drive, then the pack's parts as the VR
    // menu's Customize page left them (no list: every file).
    std::sort(files.begin(), files.end(), [](const FILESYSTEM_FIND_DATA& a, const FILESYSTEM_FIND_DATA& b) {
      return PsxrTextureParts::InWindowsOrder(a.FileName, b.FileName);
    });
    const size_t files_found = files.size();
    const PsxrTextureParts::List parts = PsxrTextureParts::List::Read(dir);
    parts.Apply(dir, files, path_of);
    if (!parts.Empty())
      INFO_LOG("Replacement textures: the pack's parts: {} of {} files", files.size(), files_found);
  }

  for (FILESYSTEM_FIND_DATA& fd : files)
  {
    if (fd.Attributes & FILESYSTEM_FILE_ATTRIBUTE_DIRECTORY)
      continue;

    VRAMReplacementHash hash;
    ReplacmentType type;
    if (!ParseReplacementFilename(fd.FileName, &hash, &type))
      continue;

    switch (type)
    {
      case ReplacmentType::VRAMWrite:
      {
        auto it = s_vram_write_replacements.find(hash);
        if (it != s_vram_write_replacements.end())
        {
          WARNING_LOG("Duplicate VRAM write replacement: '{}' and '{}'", it->second, fd.FileName);
          continue;
        }

        s_vram_write_replacements.emplace(hash, std::move(fd.FileName));
      }
      break;
    }
  }

  INFO_LOG("Found {} replacement VRAM writes for '{}'", s_vram_write_replacements.size(), s_game_id);
}

/// PSXR: the texels of a compressed picture, for a GPU that samples no ASTC (the desktop's).
static bool DecodeASTC(const PSXRKtx::Picture& picture, RGBA8Image* image)
{
  struct Decoder
  {
    astcenc_context* context = nullptr;
    Decoder()
    {
      astcenc_config config = {};
      if (astcenc_config_init(ASTCENC_PRF_LDR, PSXRKtx::BLOCK_SIZE, PSXRKtx::BLOCK_SIZE, 1, ASTCENC_PRE_FASTEST,
                              ASTCENC_FLG_DECOMPRESS_ONLY, &config) != ASTCENC_SUCCESS ||
          astcenc_context_alloc(&config, 1, &context, nullptr) != ASTCENC_SUCCESS)
      {
        context = nullptr;
      }
    }
    ~Decoder()
    {
      if (context)
        astcenc_context_free(context);
    }
  };
  static Decoder s_decoder; // textures are loaded on the core's one thread
  if (!s_decoder.context)
    return false;

  image->SetSize(picture.width, picture.height);
  void* slices[1] = {image->GetPixels()};
  astcenc_image out = {picture.width, picture.height, 1, ASTCENC_TYPE_U8, slices};
  static constexpr astcenc_swizzle swizzle = {ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A};
  const astcenc_error error = astcenc_decompress_image(s_decoder.context, picture.blocks.data(), picture.blocks.size(),
                                                       &out, &swizzle, 0);
  astcenc_decompress_reset(s_decoder.context);
  return (error == ASTCENC_SUCCESS);
}

/// PSXR: Optimize for Frame's copy of a texture (psxr_ktx.h).
static std::optional<TextureReplacements::ReplacementImage> LoadKTX(const std::string& filename)
{
  const std::optional<DynamicHeapArray<u8>> file = FileSystem::ReadBinaryFile(filename.c_str());
  if (!file.has_value())
    return std::nullopt;

  const PSXRKtx::Picture picture = PSXRKtx::Parse(file->cspan());
  if (picture.error)
  {
    ERROR_LOG("'{}': {}", Path::GetFileName(filename), picture.error);
    return std::nullopt;
  }

  if (g_gpu_device && g_gpu_device->SupportsTextureFormat(GPUTexture::Format::ASTC4x4))
  {
    std::vector<u32> blocks(picture.blocks.size() / sizeof(u32));
    std::memcpy(blocks.data(), picture.blocks.data(), picture.blocks.size());
    return TextureReplacements::ReplacementImage(picture.width, picture.height, picture.pitch, std::move(blocks));
  }

  RGBA8Image image;
  if (!DecodeASTC(picture, &image))
    return std::nullopt;
  return TextureReplacements::ReplacementImage(std::move(image));
}

const TextureReplacements::ReplacementImage* TextureReplacements::LoadTexture(const std::string& filename)
{
  auto it = s_texture_cache.find(filename);
  if (it != s_texture_cache.end())
    return &it->second;

  std::optional<ReplacementImage> image;
  if (StringUtil::EqualNoCase(Path::GetExtension(filename), "ktx"))
  {
    image = LoadKTX(filename);
  }
  else if (RGBA8Image picture; picture.LoadFromFile(filename.c_str()))
  {
    image.emplace(std::move(picture));
  }
  if (!image.has_value())
  {
    ERROR_LOG("Failed to load '{}'", Path::GetFileName(filename));
    return nullptr;
  }

  INFO_LOG("Loaded '{}': {}x{} {}", Path::GetFileName(filename), image->GetWidth(), image->GetHeight(),
           GPUTexture::GetFormatName(image->GetFormat()));
  it = s_texture_cache.emplace(filename, std::move(image.value())).first;
  return &it->second;
}

bool (*TextureReplacements::g_psxr_preload_should_stop)(u32, u32, u64) = nullptr;
void (*TextureReplacements::g_psxr_preload_stopped)(u32, u32, u64) = nullptr;

void TextureReplacements::PreloadTextures()
{
  static constexpr float UPDATE_INTERVAL = 1.0f;

  Common::Timer last_update_time;
  u32 num_textures_loaded = 0;
  const u32 total_textures = static_cast<u32>(s_vram_write_replacements.size());

#define UPDATE_PROGRESS()                                                                                              \
  if (last_update_time.GetTimeSeconds() >= UPDATE_INTERVAL)                                                            \
  {                                                                                                                    \
    Host::DisplayLoadingScreen("Preloading replacement textures...", 0, static_cast<int>(total_textures),              \
                               static_cast<int>(num_textures_loaded));                                                 \
    last_update_time.Reset();                                                                                          \
  }

  // PSXR next-memory: Azahar VR's preload stop (custom_tex_manager.cpp): every 8 textures or 64 MiB,
  // is there still room? (the host answers). PSXR_TEST_PRELOAD_DELAY_MS: a slow disk, for tests.
  u32 since_check = 0;
  u64 bytes = 0, bytes_since_check = 0;
  static const int s_test_delay_ms = [] {
    const char* env = std::getenv("PSXR_TEST_PRELOAD_DELAY_MS");
    return env ? std::atoi(env) : 0;
  }();
  for (const auto& it : s_vram_write_replacements)
  {
    UPDATE_PROGRESS();

    if (g_psxr_preload_should_stop && (since_check >= 8 || bytes_since_check >= 64 * 1048576ull))
    {
      since_check = 0;
      bytes_since_check = 0;
      if (g_psxr_preload_should_stop(num_textures_loaded, total_textures, bytes))
      {
        WARNING_LOG("Texture preload stopped at {} of {} textures ({} MiB): memory low; dropped, loading as needed",
                    num_textures_loaded, total_textures, bytes >> 20);
        s_texture_cache.clear();
#ifdef __GLIBC__
        malloc_trim(0); // what was dropped goes back to the system
#endif
        if (g_psxr_preload_stopped)
          g_psxr_preload_stopped(num_textures_loaded, total_textures, bytes);
        return;
      }
    }
    if (const ReplacementImage* image = LoadTexture(it.second))
    {
      const u64 size = image->GetSize();
      bytes += size;
      bytes_since_check += size;
    }
    since_check++;
    if (s_test_delay_ms > 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(s_test_delay_ms));
    num_textures_loaded++;
  }

#undef UPDATE_PROGRESS
}
