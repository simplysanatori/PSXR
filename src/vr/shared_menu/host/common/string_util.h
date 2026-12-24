// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: PSXR's own common/string_util.h for the shared files (src/vr_shared): only what they use,
// and only on Windows (vis/panel_art.cpp opens a font by a UTF-8 name there).

#pragma once

#ifdef _WIN32
#include <filesystem>
#include <string>

namespace Common {

/// A path rather than Azahar's wide string: std::ifstream opens one on every compiler.
inline std::filesystem::path UTF8ToUTF16W(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

} // namespace Common
#endif
