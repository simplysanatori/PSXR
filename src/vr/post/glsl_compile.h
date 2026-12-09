// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.
//
// PSXR shaders: GLSL to SPIR-V with glslang, from Azahar VR's vk_shader_util
// (CompileGLSL, CompileGLSLWithInclude: #include "file" resolved next to the file that includes
// it, then in `include_dir`), without vulkan.hpp and Azahar's settings.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace PSXR::VR::Post {

enum class ShaderStage { Vertex, Fragment };

/// SPIR-V words (Vulkan 1.0 rules, SPIR-V 1.3), or empty with the compiler's log in `error_out`.
std::vector<uint32_t> CompileGLSL(std::string_view code, ShaderStage stage,
                                  std::string* error_out = nullptr);
std::vector<uint32_t> CompileGLSLWithInclude(std::string_view code, ShaderStage stage,
                                             std::string_view include_dir,
                                             std::string* error_out = nullptr);

} // namespace PSXR::VR::Post
