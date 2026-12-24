// SPDX-License-Identifier: GPL-3.0-or-later
#include "vr/release_check.h"

#include <cstdio>

int main() {
    using namespace VR::ReleaseCheck;
    int failed = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("FAILED: %s\n", what);
            ++failed;
        }
    };
    check(IsNewer("v0.1.1", "0.1.0"), "a patch");
    check(IsNewer("0.10.0", "0.9.9"), "numbers, not text");
    check(!IsNewer("v0.1.0", "0.1.0"), "the same");
    check(!IsNewer("v0.1.0", "0.2.0"), "older");
    for (const char* tag : {"", "v", "0.1", "0.1.0.1", "0.1.0-rc1", "v2.5.1a", "01.0.0", "v9999999.0.0", "nightly-1", "-1.0.0"})
        check(!Parse(tag) && Bare(tag).empty() && !IsNewer(tag, "0.0.0"), tag);
    check(!IsNewer("0.2.0", "0.1.0-abcdef0123"), "a test build is offered nothing");
    check(Bare("v1.2.3") == "1.2.3" && Bare("1.2.3") == "1.2.3", "bare");
    check(Due(100, 0) && !Due(1000, 900) && Due(1000 + kCheckEverySeconds, 1000) && Due(5, 900), "once a day");
    std::printf("%s\n", failed ? "release_check: FAILED" : "release_check: ok");
    return failed != 0;
}
