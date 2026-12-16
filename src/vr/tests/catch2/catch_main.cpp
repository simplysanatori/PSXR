// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-memory: runs the TEST_CASEs of catch2/catch_test_macros.hpp, each SECTION once.

#include <cstdio>
#include "catch2/catch_test_macros.hpp"

int main() {
    int cases = 0;
    for (const PsxrCatch::Case& c : PsxrCatch::Cases()) {
        // Once for the case's lines, then again for each SECTION it has (the first run counts them)
        for (PsxrCatch::g_target = 0;; PsxrCatch::g_target++) {
            PsxrCatch::g_seen = 0;
            c.fn();
            if (PsxrCatch::g_target + 1 >= PsxrCatch::g_seen) {
                break;
            }
        }
        ++cases;
    }
    std::printf("%d test cases, %d checks, %d failed\n", cases, PsxrCatch::g_checks,
                PsxrCatch::g_failures);
    return PsxrCatch::g_failures == 0 ? 0 : 1;
}
