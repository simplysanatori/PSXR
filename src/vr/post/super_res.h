// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
//
// PSXR super resolution: the CPU half of Azahar VR's Super Resolution
// (src/video_core/renderer_vulkan/vk_post_process.{h,cpp}, fix/super-res-stabilise 3bb6fc016):
// the modes, the output size rule and the three fragment shaders' GLSL. No Vulkan and no glslang
// here, so the menu and the unit tests use it on their own (the pass is super_res_pass.h).
//
// The shaders are Azahar's ports of AMD FidelityFX CAS (MIT), Qualcomm Snapdragon Game Super
// Resolution 1 (BSD-3-Clause) and Azahar's own temporal upscaler after Qualcomm's SGSR 2 design
// (its Lanczos after SGSR 1, its sharpening after AMD's RCAS; not Qualcomm's SGSR 2 code). The
// notices are in slang/LICENSES.txt. Changes for PSXR are marked "PSXR".

#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace PSXR::VR::Post {

/// Azahar's ids, kept as the stored values of the Super Resolution row.
enum class SuperResMode : uint32_t {
    Off = 0,
    AmdCas = 1,
    Sgsr1 = 2,
    Sgsr2 = 3,
};

/// Computes the integer VR output scale multiplier for a given internal resolution factor
/// (e.g. 1x->2x, 2x->4x, 3x->5x, 4x->6x, 5x->6x, 6x+->same) when Super Resolution is active.
uint32_t SuperResScale(uint32_t res_scale, SuperResMode mode);

/// Computes the Super Resolution output target size for (`src_w` x `src_h`) with native console
/// size (`base_w` x `base_h`). Upscales low internal resolutions (e.g. 2x -> 4x, 3x -> 5x) while
/// capping the target at 2400x1440 (orientation-independent) and never downscaling.
std::pair<uint32_t, uint32_t> SuperResOutputSize(uint32_t base_w, uint32_t base_h, uint32_t src_w,
                                                 uint32_t src_h, SuperResMode mode);

/// The GLSL fragment source of a Super Resolution pass (Off: a plain copy).
std::string SuperResFragSource(SuperResMode mode);

/// The Super Resolution row's label for a mode (Azahar's kSuperRes).
const char* SuperResLabel(SuperResMode mode);

} // namespace PSXR::VR::Post
