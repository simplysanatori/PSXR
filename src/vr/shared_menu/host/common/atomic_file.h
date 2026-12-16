// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-rows: Azahar's Common::WriteFileAtomic for frame_xr/dynamic_resolution.cpp: the text
// to a file beside it, then renamed over it.

#pragma once

#include <cstdio>
#include <fstream>
#include <string>

namespace Common {

inline bool WriteFileAtomic(const std::string& path, const std::string& text) {
    if (path.empty() || path.back() == '/') {
        return false;
    }
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f || !(f << text) || !f.flush()) {
            return false;
        }
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

} // namespace Common
