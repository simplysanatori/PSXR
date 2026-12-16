// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR shaders: where Custom Shader's files come from. Azahar VR picks a .slang / .slangp file
// with a file browser; PSXR's VR menu has none, so the Custom Shader row lists the files of the
// shader folders (the player's own `<save>/shaders` first, then the `shaders` folder that ships
// next to psxr-vrhost) and stores the chosen file's name. No Vulkan here: the menu uses it.

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace PSXR::VR::Post {

/// The folders to list, in order (the host sets them once at start).
void SetShaderFolders(std::vector<std::filesystem::path> folders);
std::vector<std::filesystem::path> ShaderFolders();

/// The .slang and .slangp files of the folders, by name, sorted, each name once (the first
/// folder's file wins). Lists the folders again at most once a second.
std::vector<std::string> CustomShaderFiles();
/// The file a stored name means (the first folder that has it), or empty. PSXR next-files: an
/// absolute path (the VR menu's file browser keeps one) means that file, if it is a .slang or
/// .slangp file.
std::filesystem::path ResolveCustomShader(const std::string& name);

/// The Custom Shader row's number for a stored name: its place in CustomShaderFiles() plus one,
/// 0 for none (or a file that is gone); and back.
int CustomShaderNumber(const std::string& name);
std::string CustomShaderName(int number);

} // namespace PSXR::VR::Post
