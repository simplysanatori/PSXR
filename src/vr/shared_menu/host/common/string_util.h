// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: PSXR's own common/string_util.h for the shared files (src/vr_shared): only what they use,
// and only on Windows (vis/panel_art.cpp opens a font by a UTF-8 name there).

#pragma once

#ifdef _WIN32
#include <string>
#include <windows.h>

namespace Common {

inline std::wstring UTF8ToUTF16W(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) {
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    }
    return out;
}

} // namespace Common
#endif
