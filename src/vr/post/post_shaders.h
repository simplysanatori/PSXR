// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
//
// PSXR shaders: the CPU half of Azahar VR's post-process pass
// (src/video_core/renderer_vulkan/vk_post_process.{h,cpp}, fix/super-res-stabilise db2951904):
// the curated one-pass shaders' GLSL, the RetroArch .slang / .slangp parsing, the output size rule.
// No Vulkan and no glslang here, so the menu and the unit tests use it on their own.
//
// Left out for PSXR: the handheld Colour Correction profiles (GBA, GBC, DS Lite, DS Phat; no
// PlayStation screen is one of those), SimpleTex LCD (not in the PSXR set), Super Resolution (CAS,
// SGSR 1 and 2: not part of this port). PSXR additions are marked "PSXR".

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace PSXR::VR::Post {

/// Azahar's ids, kept as the stored values of the Shader row.
enum class PostShaderId : uint32_t {
    Off = 0,
    DotMatrix = 1,
    Lcd3x = 2,
    ZfastLcd = 3,
    SimpleTexLcd = 4, ///< Azahar only; not offered in PSXR
    CrtPi = 5,
    ZfastCrt = 6,
    Custom = 7,
    CrtGeom = 8,
};

struct SlangPassSpec {
    std::string shader_path;
    bool filter_linear = true;
};

struct SlangPresetSpec {
    std::vector<SlangPassSpec> passes;
    std::unordered_map<std::string, float> param_overrides;
};

struct SlangSplitResult {
    std::string vertex_glsl;
    std::string fragment_glsl;
    std::vector<std::pair<std::string, float>> params; ///< name -> default/overridden value
    std::vector<std::string> push_members;             ///< declaration order inside push_constant
    std::vector<std::string> ubo_members;              ///< declaration order inside binding 0 UBO
    uint32_t ubo_binding = 0;
    uint32_t source_binding = 2;
    uint32_t original_binding = 3;
    bool has_ubo = false;
    bool has_push = false;
};

/// Pure CPU helpers (unit-tested without Vulkan).
SlangPresetSpec ParseSlangPresetFile(const std::filesystem::path& path);
SlangSplitResult SplitSlangSource(std::string_view source,
                                  const std::unordered_map<std::string, float>& overrides = {});

/// Packs a .slang push-constant or UBO block (members in declaration order) the way RetroArch
/// lays them out: MVP, SourceSize, OriginalSize, OutputSize / FinalViewportSize, FrameCount,
/// FrameDirection, then the #pragma parameters by name (0 for unknown names); 16-byte end.
void PackSlangMembers(const std::vector<std::string>& members,
                      const std::unordered_map<std::string, float>& param_map,
                      const std::array<float, 4>& src_sz, const std::array<float, 4>& orig_sz,
                      const std::array<float, 4>& out_sz, uint32_t frame_count,
                      std::vector<uint8_t>& buf);

/// Computes the post-process output resolution for a screen of native size (`base_w` x `base_h`)
/// and current source texture size (`src_w` x `src_h`). Screen-space grid/CRT shaders render at
/// least 4x native (capped at 1600x1200) so subpixel grids and scanlines stay crisp.
std::pair<uint32_t, uint32_t> PostProcessOutputSize(uint32_t base_w, uint32_t base_h,
                                                    uint32_t src_w, uint32_t src_h,
                                                    PostShaderId shader);

/// PSXR: PostProcessOutputSize, then down to a whole number of output pixels per console pixel
/// (never below 1x), so a scanline or a grid cell is the same number of pixels everywhere: after
/// Azahar's 1600x1200 cap a PS2 picture (640x448) would be 2.5 pixels a line and a PSP picture
/// (480x272) 3.33, which beats. The CRTs get 3 pixels a line at least (at 2 their scanlines
/// vanish), past the cap if need be: PS2 1920x1344. Custom shaders keep Azahar's size.
std::pair<uint32_t, uint32_t> PostOutputSizeWhole(uint32_t base_w, uint32_t base_h, uint32_t src_w,
                                                  uint32_t src_h, PostShaderId shader);

/// PSXR: the console's pixels per picture pixel: the eye picture's height against the console's
/// usual lines (PS1 240, PS2 448, PSP 272), rounded, at least 1. A libretro core's base size
/// carries its upscale (DuckStation at 2x says 640x480), so it can't be used.
uint32_t NativeScale(std::string_view console, uint32_t width, uint32_t height);

/// The vertex shader of the curated passes (one triangle over the target).
std::string_view BuiltinVertSource();
/// PSXR super resolution: the curated shaders' fragment header (sampler, push block, SampleColor),
/// which CAS and SGSR 1 use too (super_res.h).
std::string_view BuiltinFragHeader();
/// The GLSL fragment source of a curated shader (Off: a plain copy).
std::string BuiltinFragSource(PostShaderId shader);
/// The curated shaders sample bilinear (the CRTs) or nearest (the LCDs).
bool BuiltinFilterLinear(PostShaderId shader);
/// The shaders whose picture CRT Curvature bends (Azahar's: CRT (crt-pi), Fast CRT, CRT Geom).
bool UsesCurvature(PostShaderId shader);

/// The Shader row's choices for a console, in menu order (Azahar's ShadersFor, the PSXR set:
/// TV consoles get the CRTs, the PSP the LCDs too). `console` "PS1", "PS2", "PSP"; anything else
/// gets every PSXR choice.
std::vector<PostShaderId> ShadersFor(std::string_view console);
/// The Shader row's label for an id (Azahar's tab_menu.cpp kShaders).
const char* ShaderLabel(PostShaderId shader);

} // namespace PSXR::VR::Post
