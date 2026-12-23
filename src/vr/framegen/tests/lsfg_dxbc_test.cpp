// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen, tests: the DXBC translator (lsfg_dxbc.c) on hand-made shaders (dxbc_asm.h): what
// it takes, what it refuses, and that broken input gives nothing worse than NULL. What the
// shaders compute is lsfg_shader_test's part (it needs a GPU).

#include <cstdio>
#include <cstdlib>
#include <set>

#include "vr/framegen/lsfg/lsfg_dxbc.h"
#include "vr/framegen/tests/dxbc_asm.h"

using namespace PSXR::VR::FrameGen::Test;

namespace {

int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                   \
            g_failed++;                                                                            \
        }                                                                                          \
    } while (0)

std::vector<uint32_t> Translate(uint32_t id, const std::vector<uint8_t>& dxbc, int fp16) {
    uint32_t n = 0;
    uint32_t* w = lsfg_dxbc_translate(id, dxbc.data(), dxbc.size(), fp16, &n);
    CHECK((w != nullptr) == (n != 0));
    std::vector<uint32_t> out(w, w + n);
    std::free(w);
    return out;
}

/// The module holds together: instructions fill it, and it has the capability or not.
bool Whole(const std::vector<uint32_t>& w, bool float16) {
    if (w.size() < 5 || w[0] != 0x07230203u) {
        return false;
    }
    std::set<uint32_t> caps;
    size_t at = 5;
    while (at < w.size() && w[at] >> 16) {
        if ((w[at] & 0xFFFF) == 17 && at + 1 < w.size()) {
            caps.insert(w[at + 1]);
        }
        at += w[at] >> 16;
    }
    return at == w.size() && (w.back() & 0xFFFF) == 56 && (caps.count(9) != 0) == float16;
}

} // namespace

int main() {
    for (const Case& c : Cases()) {
        for (const int fp16 : {1, 0}) {
            const bool ok = Whole(Translate(kCaseShader, c.dxbc, fp16), fp16 != 0);
            if (!ok) {
                std::printf("%s (fp16 %d)\n", c.name, fp16);
            }
            CHECK(ok);
        }
        // Another shader's resources, or none of LSFG's shaders.
        CHECK(Translate(292, c.dxbc, 1).empty());
        CHECK(Translate(17, c.dxbc, 1).empty());
        // Cut short anywhere.
        for (size_t n = 0; n < c.dxbc.size(); n++) {
            CHECK(Translate(kCaseShader, {c.dxbc.begin(), c.dxbc.begin() + long(n)}, 1).empty());
        }
    }
    // Refused, not guessed at.
    const Words r1 = Src(1, "xyzw");
    CHECK(Translate(kCaseShader, Finish(Begin(false, 2)), 1).empty());                    // a second texture
    CHECK(Translate(kCaseShader, Finish(Begin().Op(75, {Dst(0, "x"), r1})), 1).empty()); // sqrt
    CHECK(Translate(kCaseShader, Finish(Begin().Op(MOV, {Dst(4, "x"), r1})), 1).empty()); // r4 of 4
    CHECK(Translate(kCaseShader, Finish(Begin().Op(MOV, {Dst(0, "x"), Src(9, "x")})), 1).empty());
    CHECK(Translate(kCaseShader, Finish(Begin().Op(MOV, {Dst(0, "x")})), 1).empty()); // too few
    CHECK(Translate(kCaseShader, Finish(Begin().Op(MOV, {Dst(0, "x"), r1, r1})), 1).empty());
    CHECK(Translate(kCaseShader, Finish(Begin().Op(ENDIF, {})), 1).empty());
    CHECK(Translate(kCaseShader, Finish(Begin().Op(ELSE, {})), 1).empty());
    CHECK(Translate(kCaseShader, Finish(Begin().Op(IF, {r1})), 1).empty()); // never ends
    CHECK(Translate(kCaseShader, Finish(Begin().Op(RET, {})), 1).empty());  // code after the end
    CHECK(Translate(kCaseShader, Finish(Begin().Op(SYNC, {}, 1)), 1).empty());
    {
        Asm deep = Begin();
        for (int i = 0; i < 64; i++) {
            deep.Op(IF, {r1});
        }
        for (int i = 0; i < 64; i++) {
            deep.Op(ENDIF, {});
        }
        CHECK(Translate(kCaseShader, Finish(deep), 1).empty());
    }
    // Broken at random: NULL or a whole module, never a crash (run it under ASan too).
    uint32_t seed = 1;
    const auto next = [&seed] { return (seed = seed * 1664525u + 1013904223u) >> 8; };
    int taken = 0;
    for (int i = 0; i < 20000; i++) {
        static const std::vector<Case> cases = Cases();
        std::vector<uint8_t> b = cases[next() % cases.size()].dxbc;
        for (uint32_t k = next() % 3 + 1; k; k--) {
            const size_t at = next() % 4 ? 44 + next() % (b.size() - 44) : next() % b.size();
            b[at] = uint8_t(next() % 2 ? b[at] ^ 1u << next() % 8 : next());
        }
        const std::vector<uint32_t> w = Translate(kCaseShader, b, 1);
        if (!w.empty()) {
            taken++;
            CHECK(Whole(w, true));
        }
    }
    std::printf("lsfg_dxbc_test: %d checks, %d failed (%d of 20000 broken shaders still translate)\n",
                g_checks, g_failed, taken);
    return g_failed ? 1 : 0;
}
