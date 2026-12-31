// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: the program's locale on Windows (pcsx2-qt's main). Text and dates are the user's, numbers stay C's. The cores
// write shaders and settings with C++ streams, and the global locale is theirs too: with the user's whole locale 1024
// came out as "1,024" (1.5 as "1,5" in German), no PS1 shader compiled and the picture fell back to software.

#pragma once

#include <clocale>
#include <locale>

namespace PSXR {

/// `user`: the locale's name, "" the system's.
inline void SetProgramLocale(const char* user = "") {
    std::locale::global(
        std::locale(std::locale::classic(), user, std::locale::ctype | std::locale::time));
    // The C library's half. global() sets it only when the mixed locale has a name, which differs between
    // standard libraries.
    std::setlocale(LC_ALL, "C");
    std::setlocale(LC_CTYPE, user);
    std::setlocale(LC_TIME, user);
}

} // namespace PSXR
