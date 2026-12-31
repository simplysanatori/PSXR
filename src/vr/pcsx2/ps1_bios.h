// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: the PS1 BIOS files in a folder, told by what they are (Sony's stamp at a PS1 BIOS's size), not by name: what
// the setup wizard and the BIOS page say. The PS1 core picks the one a game starts with (its psxr_bios_choice.h).

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace PSXR::Ps1Bios {

/// `path`, UTF-8 as PCSX2 has its paths, on every platform (Windows' narrow paths are in its own code page).
inline std::filesystem::path PathOf(std::string_view path) {
    return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

inline bool IsPs1Bios(const std::filesystem::path& file) {
    static constexpr std::uintmax_t kSize = 512 * 1024;
    static constexpr std::string_view kStamp = "Sony Computer Entertainment Inc.";
    static constexpr std::streamoff kStampAt = 0x108;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec) || std::filesystem::file_size(file, ec) != kSize || ec) {
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    char read[kStamp.size()] = {};
    return in.seekg(kStampAt) && in.read(read, sizeof(read)) &&
           std::memcmp(read, kStamp.data(), kStamp.size()) == 0;
}

/// Their file names (UTF-8), sorted. Only the folder's own files, as PCSX2 looks for its BIOS.
inline std::vector<std::string> InFolder(std::string_view folder) {
    std::vector<std::string> names;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(PathOf(folder), ec), end; !ec && it != end; it.increment(ec)) {
        if (IsPs1Bios(it->path())) {
            const std::u8string name = it->path().filename().u8string();
            names.emplace_back(name.begin(), name.end());
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

} // namespace PSXR::Ps1Bios
