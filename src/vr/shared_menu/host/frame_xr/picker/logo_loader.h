// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: PSXR's own frame_xr/picker/logo_loader.h for the shared files (src/vr_shared): Azahar VR's
// FindArtFile looks in its art folder (its picker's logo and fonts); PSXR has none. The stats
// panel (vis/panel_art.cpp) asks it for Noto Sans first and then looks in the Linux
// distributions' font folders itself; on Android, Noto Sans is in /system/fonts when the system
// has it (as the headset keyboard looks, vr/keyboard/art.cpp).
// PSXR next-visuals: an Android without Noto Sans Regular gets the shared menu's own font instead (Google
// Sans Flex, embedded in menu/md3_fonts.h: 400 for Regular, 700 for Bold), handed over as an
// in-memory file, as panel_art reads a font from a path. PSXR_PANEL_MENU_FONT=1 does it on any
// system (a desktop look at the fallback).

#pragma once

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>

#if defined(__linux__) || defined(__ANDROID__)
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "frame_xr/menu/md3_fonts.h"

namespace frame_xr::picker {

namespace detail {

/// The bytes of a base64 text (whitespace and anything else skipped).
inline std::string DecodeBase64(const char* text) {
    std::string out;
    uint32_t bits = 0;
    int nbits = 0;
    for (const char* p = text; *p; p++) {
        const char c = *p;
        int v = -1;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        if (v < 0) continue;
        bits = (bits << 6) | static_cast<uint32_t>(v);
        nbits += 6;
        if (nbits >= 8) {
            nbits -= 8;
            out.push_back(static_cast<char>((bits >> nbits) & 0xFF));
        }
    }
    return out;
}

/// The menu's font for `name` as a file (/proc/self/fd/N of an in-memory file), made once; empty
/// where there is no such file.
inline std::string MenuFontFile(const std::string& name) {
#if (defined(__linux__) || defined(__ANDROID__)) && defined(SYS_memfd_create)
    static std::map<std::string, std::string> made;
    if (const auto it = made.find(name); it != made.end()) {
        return it->second;
    }
    const bool bold = name.find("Bold") != std::string::npos;
    const std::string bytes = DecodeBase64(bold ? ::FrameXr::Menu::Fonts::kSans700
                                                : ::FrameXr::Menu::Fonts::kSans400);
    std::string path;
    const int fd = static_cast<int>(syscall(SYS_memfd_create, "psxr-panel-font", 0));
    if (fd >= 0) {
        std::size_t done = 0;
        while (done < bytes.size()) {
            const ssize_t n = write(fd, bytes.data() + done, bytes.size() - done);
            if (n <= 0) break;
            done += static_cast<std::size_t>(n);
        }
        if (done == bytes.size()) {
            path = "/proc/self/fd/" + std::to_string(fd); // kept open: the file lives with it
        } else {
            close(fd);
        }
    }
    made[name] = path;
    return path;
#else
    static_cast<void>(name);
    return {};
#endif
}

} // namespace detail

/// The file `name` (NotoSans-Regular.ttf, NotoSans-Bold.ttf) where PSXR finds it, else empty.
inline std::string FindArtFile(const std::string& name) {
    if (const char* env = std::getenv("PSXR_PANEL_MENU_FONT"); env && env[0] == '1') {
        return detail::MenuFontFile(name);
    }
#if defined(__ANDROID__)
    const std::string path = "/system/fonts/" + name;
    if (std::ifstream(path).good()) {
        return path;
    }
    // Noto Sans Regular there without its Bold: panel_art draws bold with the Regular (one family).
    if (std::ifstream("/system/fonts/NotoSans-Regular.ttf").good()) {
        return {};
    }
    return detail::MenuFontFile(name);
#else
    return {};
#endif
}

} // namespace frame_xr::picker
