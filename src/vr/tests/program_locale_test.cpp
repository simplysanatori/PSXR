// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// program_locale.h: numbers stay C's under a locale that groups digits or has a decimal comma.

#include "vr/program_locale.h"

#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>

static int s_failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            s_failures++;                                                                          \
            std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                 \
        }                                                                                          \
    } while (0)

static std::string Shader() {
    std::ostringstream ss;
    ss << "uint2(" << 1024 << ", " << 512 << ") * " << 1.5f;
    return ss.str();
}

static void Locale() {
    // The locales a machine has differ: every one of these that is there, and "" (the system's) always.
    int grouping = 0;
    for (const char* name : {"", "en_US.UTF-8", "de_DE.UTF-8", "fr_FR.UTF-8", "English_United States.utf8"}) {
        if (!std::setlocale(LC_ALL, name)) {
            continue;
        }
        std::locale::global(std::locale(name));
        grouping += Shader() != "uint2(1024, 512) * 1.5"; // what 0.1.0 had
        PSXR::SetProgramLocale(name);
        CHECK(Shader() == "uint2(1024, 512) * 1.5");
        CHECK(std::strtod("1.5", nullptr) == 1.5);
        CHECK(std::string(std::localeconv()->decimal_point) == ".");
        char text[16];
        std::snprintf(text, sizeof(text), "%.1f", 1.5);
        CHECK(std::string(text) == "1.5");
    }
    std::printf("program locale: %d of this machine's locales write numbers their own way\n", grouping);
    std::locale::global(std::locale::classic());
}

int main() {
    Locale();
    std::printf("%s\n", s_failures ? "FAILED" : "program_locale_test: all passed");
    return s_failures ? 1 : 0;
}
