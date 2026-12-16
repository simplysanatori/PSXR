// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-rows: what frame_xr/dynamic_resolution.cpp reads of Azahar's FileUtil: the user folder
// (PSXR's data folder, set by src/vr/dynamic_res.cpp) and a whole file.

#pragma once

#include <cstddef>
#include <fstream>
#include <sstream>
#include <string>

namespace FileUtil {

enum class UserPath { UserDir };

/// With its last '/'; empty: none (nothing is remembered).
inline std::string g_user_dir;

inline std::string GetUserPath(UserPath) {
    return g_user_dir;
}

inline std::size_t ReadFileToString(bool, const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return 0;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return out.size();
}

} // namespace FileUtil
