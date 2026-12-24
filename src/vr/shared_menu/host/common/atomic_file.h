// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-rows: Azahar's Common::WriteFileAtomic for frame_xr/dynamic_resolution.cpp: the text
// to a file beside it, synced (a freeze and a reboot keep the crash guard's marker), then renamed
// over it, and the folder synced.

#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace Common {

/// fsync of a file or a folder by its path (nothing on Windows).
inline void SyncPath(const std::string& path) {
#ifndef _WIN32
    if (const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) {
        ::fsync(fd);
        ::close(fd);
    }
#else
    (void)path;
#endif
}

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
    SyncPath(tmp);
    // std::filesystem's: it replaces the file on Windows too, where std::rename fails.
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        return false;
    }
    const std::size_t slash = path.rfind('/');
    SyncPath(slash == std::string::npos ? "." : path.substr(0, slash + 1));
    return true;
}

} // namespace Common
