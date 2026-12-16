// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/post/shader_files.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <mutex>
#include <set>

namespace PSXR::VR::Post {
namespace {

struct Cache {
    std::mutex mutex;
    std::vector<std::filesystem::path> folders;
    std::vector<std::string> files;
    std::chrono::steady_clock::time_point listed{};
    bool valid = false;
};

Cache& TheCache() {
    static Cache cache;
    return cache;
}

bool IsShaderFile(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".slang" || ext == ".slangp";
}

std::vector<std::string> List(const std::vector<std::filesystem::path>& folders) {
    std::set<std::string> names;
    for (const auto& folder : folders) {
        std::error_code ec;
        for (std::filesystem::directory_iterator it{folder, ec}, end; !ec && it != end;
             it.increment(ec)) {
            if (it->is_regular_file(ec) && IsShaderFile(it->path())) {
                names.insert(it->path().filename().string());
            }
        }
    }
    return {names.begin(), names.end()};
}

} // namespace

void SetShaderFolders(std::vector<std::filesystem::path> folders) {
    Cache& c = TheCache();
    std::scoped_lock lock{c.mutex};
    c.folders = std::move(folders);
    c.valid = false;
}

std::vector<std::filesystem::path> ShaderFolders() {
    Cache& c = TheCache();
    std::scoped_lock lock{c.mutex};
    return c.folders;
}

std::vector<std::string> CustomShaderFiles() {
    Cache& c = TheCache();
    std::scoped_lock lock{c.mutex};
    const auto now = std::chrono::steady_clock::now();
    if (!c.valid || now - c.listed > std::chrono::seconds(1)) {
        c.files = List(c.folders);
        c.listed = now;
        c.valid = true;
    }
    return c.files;
}

std::filesystem::path ResolveCustomShader(const std::string& name) {
    // PSXR next-files: a file picked anywhere with Install from Zip's browser is kept by its path
    // (Azahar's custom_shader): a .slang or .slangp file that is there.
    if (const std::filesystem::path p{name}; p.is_absolute()) {
        std::string ext = p.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
        std::error_code ec;
        return (ext == ".slang" || ext == ".slangp") && std::filesystem::is_regular_file(p, ec)
                   ? p
                   : std::filesystem::path{};
    }
    if (name.empty() || name.find('/') != std::string::npos ||
        name.find('\\') != std::string::npos || name == "." || name == "..") {
        return {};
    }
    for (const auto& folder : ShaderFolders()) {
        std::error_code ec;
        const std::filesystem::path p = folder / name;
        if (std::filesystem::is_regular_file(p, ec)) {
            return p;
        }
    }
    return {};
}

int CustomShaderNumber(const std::string& name) {
    if (name.empty()) {
        return 0;
    }
    const std::vector<std::string> files = CustomShaderFiles();
    const auto it = std::find(files.begin(), files.end(), name);
    return it == files.end() ? 0 : static_cast<int>(it - files.begin()) + 1;
}

std::string CustomShaderName(int number) {
    const std::vector<std::string> files = CustomShaderFiles();
    if (number < 1 || number > static_cast<int>(files.size())) {
        return {};
    }
    return files[static_cast<std::size_t>(number - 1)];
}

} // namespace PSXR::VR::Post
