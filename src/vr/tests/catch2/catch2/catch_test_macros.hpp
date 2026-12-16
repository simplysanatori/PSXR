// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-memory: the few Catch2 macros Azahar VR's tests use (TEST_CASE, SECTION, REQUIRE,
// REQUIRE_FALSE, CHECK, CHECK_FALSE), so a shared test (src/vr_shared/tests) builds as it is without
// Catch2. Each SECTION runs once, with its TEST_CASE's own lines before it run again for it, as in
// Catch2; a failed check is printed and counted, and the run goes on (REQUIRE does not stop it).
// main is in catch_main.cpp.

#pragma once

#include <cstdio>
#include <vector>

namespace PsxrCatch {
struct Case {
    const char* name;
    void (*fn)();
};
inline std::vector<Case>& Cases() {
    static std::vector<Case> cases;
    return cases;
}
inline bool Register(const char* name, void (*fn)()) {
    Cases().push_back({name, fn});
    return true;
}
inline int g_target = 0, g_seen = 0, g_failures = 0, g_checks = 0;
inline bool EnterSection() {
    return g_seen++ == g_target;
}
inline void Check(bool ok, const char* what, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, what);
        ++g_failures;
    }
}
} // namespace PsxrCatch

#define PSXR_CATCH_CAT2(a, b) a##b
#define PSXR_CATCH_CAT(a, b) PSXR_CATCH_CAT2(a, b)
#define TEST_CASE(name, ...)                                                                       \
    static void PSXR_CATCH_CAT(psxr_test_, __LINE__)();                                            \
    static const bool PSXR_CATCH_CAT(psxr_reg_, __LINE__) =                                        \
        PsxrCatch::Register(name, PSXR_CATCH_CAT(psxr_test_, __LINE__));                           \
    static void PSXR_CATCH_CAT(psxr_test_, __LINE__)()
#define SECTION(...) if (PsxrCatch::EnterSection())
#define CHECK(...) PsxrCatch::Check(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)
#define CHECK_FALSE(...) PsxrCatch::Check(!(__VA_ARGS__), "!(" #__VA_ARGS__ ")", __FILE__, __LINE__)
#define REQUIRE(...) CHECK(__VA_ARGS__)
#define REQUIRE_FALSE(...) CHECK_FALSE(__VA_ARGS__)
