// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen, tests only: small hand-made DXBC compute shaders for lsfg_dxbc.c, with what they
// write. Nothing of Lossless Scaling is in them. Each has shader 290's resources (one sampler, one
// texture, one RGBA8 output) and an 8 x 8 group, and writes one colour a pixel.

#pragma once

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace PSXR::VR::FrameGen::Test {

constexpr uint32_t kCaseShader = 290;

inline uint32_t Bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

using Words = std::vector<uint32_t>;

enum : uint32_t { kNeg = 1, kAbs = 2, kHalf = 1 << 8, kSat = 1 << 2 };

inline Words Operand(uint32_t token, uint32_t mods, std::initializer_list<uint32_t> index) {
    Words w{token | uint32_t(index.size()) << 20};
    if (mods) {
        w[0] |= 0x80000000u;
        w.push_back(1u | (mods & 3u) << 6 | (mods & kHalf ? 1u << 14 : 0u));
    }
    w.insert(w.end(), index);
    return w;
}
inline uint32_t Swizzle(const char* s) {
    uint32_t t = 2 | 1 << 2, last = 0;
    for (int i = 0; i < 4; i++) {
        if (*s) {
            last = *s == 'x' ? 0 : *s == 'y' ? 1 : *s == 'z' ? 2 : 3;
            s++;
        }
        t |= last << (4 + 2 * i);
    }
    return t;
}
inline uint32_t Mask(const char* s) {
    uint32_t t = 2;
    for (; *s; s++) {
        t |= 1u << (4 + (*s == 'x' ? 0 : *s == 'y' ? 1 : *s == 'z' ? 2 : 3));
    }
    return t;
}
inline Words Dst(uint32_t reg, const char* mask, uint32_t mods = 0) {
    return Operand(Mask(mask), mods, {reg});
}
inline Words Src(uint32_t reg, const char* swz, uint32_t mods = 0) {
    return Operand(Swizzle(swz), mods, {reg});
}
inline Words ImmU(uint32_t x, uint32_t y, uint32_t z, uint32_t w) {
    return {2 | 4 << 12, x, y, z, w};
}
inline Words Imm(float x, float y, float z, float w) {
    return ImmU(Bits(x), Bits(y), Bits(z), Bits(w));
}
inline Words Imm1(uint32_t x) {
    return {1 | 4 << 12, x};
}
inline Words Null() {
    return {13 << 12};
}
inline Words ThreadId(const char* swz) {
    return {Swizzle(swz) | 32 << 12};
}
inline Words GroupThreadId(const char* swz) {
    return {Swizzle(swz) | 34 << 12};
}

struct Asm {
    Words w{0x00050050u, 0};
    Asm& Op(uint32_t op, std::initializer_list<Words> operands, uint32_t ctl = 0, Words ext = {}) {
        Words i{op | ctl << 11 | (ext.empty() ? 0u : 0x80000000u)};
        i.insert(i.end(), ext.begin(), ext.end());
        for (const Words& o : operands) {
            i.insert(i.end(), o.begin(), o.end());
        }
        i[0] |= uint32_t(i.size()) << 24;
        w.insert(w.end(), i.begin(), i.end());
        return *this;
    }
};

enum : uint32_t {
    ADD = 0, AND = 1, DIV = 14, DP3 = 16, DP4 = 17, ELSE = 18, ENDIF = 21, EXP = 25, GE = 29,
    IADD = 30, IF = 31, IEQ = 32, IMAD = 35, IMUL = 38, INE = 39, ISHL = 41, ITOF = 43, LOG = 47,
    MAD = 50, MIN = 51, MAX = 52, MOV = 54, MOVC = 55, MUL = 56, RESINFO = 61, RET = 62,
    SAMPLE_L = 72, UDIV = 78, USHR = 85, UTOF = 86, STORE_UAV = 164, LD_STRUCTURED = 167,
    STORE_STRUCTURED = 168, SYNC = 190,
};
constexpr uint32_t kIfNonZero = 1 << 7;

/// The declarations: `textures` lets a test ask for more than shader 290 has.
inline Asm Begin(bool groupshared = false, uint32_t textures = 1) {
    Asm a;
    a.Op(106, {}, 0x31);                                                // global flags
    a.Op(90, {Operand(6 << 12, 0, {0})});                               // sampler s0
    for (uint32_t t = 0; t < textures; t++) {
        a.Op(88, {Operand(Swizzle("xyzw") | 7 << 12, 0, {t}), {0x5555}}, 3); // Texture2D
    }
    a.Op(156, {Operand(Mask("xyzw") | 30 << 12, 0, {0}), {0x5555}}, 3); // RWTexture2D u0
    a.Op(95, {{Mask("xyz") | 34 << 12}});                               // SV_GroupThreadID
    a.Op(95, {{Mask("xyz") | 32 << 12}});                               // SV_DispatchThreadID
    a.Op(104, {{4}});                                                   // four temps
    if (groupshared) {
        a.Op(160, {Operand(31 << 12, 0, {0}), {8}, {64}});              // uint2 g0[64]
    }
    a.Op(155, {{8, 8, 1}});
    return a;
}

/// Wraps the code in a container.
inline std::vector<uint8_t> Contain(Asm a) {
    a.w[1] = uint32_t(a.w.size());
    const uint32_t bytes = uint32_t(a.w.size() * 4);
    Words c{0x43425844u, 0, 0, 0, 0, 1, 44 + bytes, 1, 36, 0x58454853u, bytes};
    c.insert(c.end(), a.w.begin(), a.w.end());
    std::vector<uint8_t> out(c.size() * 4);
    std::memcpy(out.data(), c.data(), out.size());
    return out;
}

/// Writes r0 to the pixel, returns, and wraps the code in a container.
inline std::vector<uint8_t> Finish(Asm a) {
    a.Op(STORE_UAV, {Operand(Mask("xyzw") | 30 << 12, 0, {0}), ThreadId("xyyy"), Src(0, "xyzw")});
    a.Op(RET, {});
    return Contain(a);
}

/// A shader with the resources of LSFG's `id` that writes grey to its outputs (fake_dll.h).
inline std::vector<uint8_t> GreyShader(uint32_t id) {
    struct Resources {
        uint32_t first, last, cbs, samplers, textures, outputs;
    };
    constexpr Resources kAll[] = {
        {255, 255, 1, 1, 1, 7}, {256, 256, 1, 2, 5, 1}, {280, 280, 1, 2, 5, 3},
        {281, 281, 1, 2, 6, 1}, {282, 282, 0, 1, 3, 2}, {283, 284, 0, 1, 2, 2},
        {285, 285, 1, 2, 4, 1}, {286, 286, 0, 1, 3, 2}, {287, 288, 0, 1, 2, 2},
        {289, 289, 1, 2, 4, 1}, {290, 291, 0, 1, 1, 1}, {292, 292, 0, 1, 1, 2},
        {293, 293, 0, 1, 2, 2}, {294, 296, 0, 1, 1, 1}, {297, 297, 1, 2, 2, 1},
        {298, 298, 0, 1, 6, 2}, {299, 301, 0, 1, 2, 2}, {302, 302, 1, 1, 2, 6},
    };
    Asm a;
    for (const Resources& r : kAll) {
        if (id < r.first || id > r.last) {
            continue;
        }
        if (r.cbs) {
            a.Op(89, {Operand(Swizzle("xyzw") | 8 << 12, 0, {0, 3})});
        }
        for (uint32_t i = 0; i < r.samplers; i++) {
            a.Op(90, {Operand(6 << 12, 0, {i})});
        }
        for (uint32_t i = 0; i < r.textures; i++) {
            a.Op(88, {Operand(Swizzle("xyzw") | 7 << 12, 0, {i}), {0x5555}}, 3);
        }
        for (uint32_t i = 0; i < r.outputs; i++) {
            a.Op(156, {Operand(Mask("xyzw") | 30 << 12, 0, {i}), {0x5555}}, 3);
        }
        a.Op(95, {{Mask("xy") | 32 << 12}});
        a.Op(155, {{8, 8, 1}});
        for (uint32_t i = 0; i < r.outputs; i++) {
            a.Op(STORE_UAV, {Operand(Mask("xyzw") | 30 << 12, 0, {i}), ThreadId("xyyy"),
                             Imm(0.5f, 0.5f, 0.5f, 1.0f)});
        }
        a.Op(RET, {});
    }
    return Contain(a);
}

struct Case {
    const char* name;
    std::vector<uint8_t> dxbc;
    float even[4], odd[4]; ///< what a pixel with an even x gets, and one with an odd x
};

/// The texture they read: 96 x 64, x / 255, y / 255, 0.5, 1.
inline std::vector<Case> Cases() {
    const auto tgsm = [](uint32_t token) { return Operand(token | 31 << 12, 0, {0}); };
    const Words tex = Operand(Swizzle("xyzw") | 7 << 12, 0, {0}), smp = Operand(6 << 12, 0, {0});
    std::vector<Case> c;
    c.push_back({"mov_sat", Finish(Begin()
        .Op(MOV, {Dst(1, "xyzw"), Imm(0.25f, 0.5f, 2.0f, -1.0f)})
        .Op(MOV, {Dst(0, "xyzw"), Src(1, "xyzw")}, kSat)),
        {0.25f, 0.5f, 1, 0}, {0.25f, 0.5f, 1, 0}});
    // 16 bits, a mix of both, back to 32, a write to one component of a vector
    c.push_back({"min16float", Finish(Begin()
        .Op(MOV, {Dst(1, "xyzw", kHalf), Imm(0.125f, 0.25f, 0.5f, 1.0f)})
        .Op(ADD, {Dst(1, "yzw", kHalf), Src(1, "xxyz", kHalf), Src(1, "xxyw", kHalf | kNeg)})
        .Op(MOV, {Dst(2, "xyzw"), Imm(0.5f, 0.75f, 0.25f, 2.0f)})
        .Op(MUL, {Dst(3, "xyzw", kHalf), Src(2, "xyzw"), Src(1, "xxxw", kHalf | kAbs)})
        .Op(MOV, {Dst(0, "xyzw"), Src(3, "wzyx", kHalf)})),
        {1.0f, 0.03125f, 0.09375f, 0.0625f}, {1.0f, 0.03125f, 0.09375f, 0.0625f}});
    // both branches, other types on each side, a register only one side writes
    c.push_back({"if_else", Finish(Begin()
        .Op(AND, {Dst(1, "x"), ThreadId("xxxx"), Imm1(1)})
        .Op(MOV, {Dst(0, "xyzw"), Imm(0.1f, 0.2f, 0.3f, 0.4f)})
        .Op(IF, {Src(1, "xxxx")}, kIfNonZero)
        .Op(MOV, {Dst(2, "xy", kHalf), Imm(0.5f, 0.75f, 0, 0)})
        .Op(MOV, {Dst(0, "w"), Imm1(Bits(1.0f))})
        .Op(ELSE, {})
        .Op(UTOF, {Dst(2, "xy"), Src(1, "xxxx")})
        .Op(ADD, {Dst(2, "xy"), Src(2, "xyyy"), Imm(0.25f, 0.6f, 0, 0)})
        .Op(ENDIF, {})
        .Op(MOV, {Dst(0, "xy"), Src(2, "xyyy")})),
        {0.25f, 0.6f, 0.3f, 0.4f}, {0.5f, 0.75f, 0.3f, 1.0f}});
    // no else, one in another, and if zero
    c.push_back({"nested_if", Finish(Begin()
        .Op(AND, {Dst(1, "xy"), ThreadId("xyyy"), ImmU(1, 0, 0, 0)})
        .Op(MOV, {Dst(0, "xyzw"), Imm(0, 0, 0, 1)})
        .Op(IF, {Src(1, "yyyy")})
        .Op(ADD, {Dst(0, "x"), Src(0, "xxxx"), Imm1(Bits(0.25f))})
        .Op(IF, {Src(1, "xxxx")}, kIfNonZero)
        .Op(ADD, {Dst(0, "xy"), Src(0, "xxxx"), Imm(0.25f, 0.5f, 0, 0)})
        .Op(ENDIF, {})
        .Op(ADD, {Dst(0, "z"), Src(0, "xxxx"), Imm1(Bits(0.25f))})
        .Op(ENDIF, {})),
        {0.25f, 0, 0.5f, 1}, {0.5f, 0.75f, 0.75f, 1}});
    c.push_back({"udiv", Finish(Begin()
        .Op(MOV, {Dst(1, "xyzw"), ImmU(200, 7, 100, 9)})
        .Op(UDIV, {Dst(2, "xy"), Dst(3, "xy"), Src(1, "xzzz"), Src(1, "yywy")})
        .Op(UDIV, {Dst(2, "z"), Null(), Src(1, "xxxx"), Imm1(0)})
        .Op(USHR, {Dst(2, "z"), Src(2, "zzzz"), Imm1(24)})
        .Op(MOV, {Dst(2, "w"), Src(3, "yyyy")})
        .Op(UTOF, {Dst(0, "xyzw"), Src(2, "xyzw")})
        .Op(MUL, {Dst(0, "xyzw"), Src(0, "xyzw"), Imm(1 / 255.f, 1 / 255.f, 1 / 255.f, 1 / 255.f)})),
        {28 / 255.f, 14 / 255.f, 1, 2 / 255.f}, {28 / 255.f, 14 / 255.f, 1, 2 / 255.f}});
    c.push_back({"int", Finish(Begin()
        .Op(MOV, {Dst(1, "xyzw"), ImmU(3, 5, 33, 64)})
        .Op(ISHL, {Dst(2, "x"), Src(1, "xxxx"), Src(1, "zzzz")})                   // 3 << 1
        .Op(IMAD, {Dst(2, "y"), Src(1, "xxxx"), Src(1, "yyyy"), Imm1(uint32_t(-5))}) // 10
        .Op(IMUL, {Null(), Dst(2, "z"), Src(1, "yyyy"), Src(1, "zzzz")})           // 165
        .Op(IADD, {Dst(2, "w"), Src(1, "wwww"), Src(1, "xxxx", kNeg)})             // 61
        .Op(ITOF, {Dst(0, "xyzw"), Src(2, "xyzw")})
        .Op(DIV, {Dst(0, "xyzw"), Src(0, "xyzw"), Imm(255, 255, 255, 255)})),
        {6 / 255.f, 10 / 255.f, 165 / 255.f, 61 / 255.f},
        {6 / 255.f, 10 / 255.f, 165 / 255.f, 61 / 255.f}});
    c.push_back({"compare", Finish(Begin()
        .Op(AND, {Dst(1, "x"), ThreadId("xxxx"), Imm1(1)})
        .Op(IEQ, {Dst(1, "y"), Src(1, "xxxx"), Imm1(1)})
        .Op(INE, {Dst(1, "z"), Src(1, "xxxx"), Imm1(1)})
        .Op(MOV, {Dst(2, "xy", kHalf), Imm(0.5f, 0.25f, 0, 0)})
        .Op(GE, {Dst(1, "w"), Src(2, "xxxx", kHalf), Src(2, "yyyy", kHalf)})
        .Op(AND, {Dst(1, "z"), Src(1, "zzzz"), Src(1, "wwww")})
        .Op(MOVC, {Dst(0, "xy"), Src(1, "yzzz"), Imm(0.2f, 0.3f, 0, 0), Imm(0.8f, 0.9f, 0, 0)})
        .Op(AND, {Dst(0, "zw"), Src(1, "yyyw"), ImmU(0, 0, Bits(1.0f), Bits(0.5f))})),
        {0.8f, 0.3f, 0, 0.5f}, {0.2f, 0.9f, 1, 0.5f}});
    c.push_back({"min_max_nan", Finish(Begin()
        .Op(MOV, {Dst(1, "xyzw"), ImmU(0x7FC00000u, Bits(0.5f), Bits(0.25f), Bits(-3.0f))})
        .Op(MAX, {Dst(0, "x"), Src(1, "xxxx"), Src(1, "yyyy")})
        .Op(MIN, {Dst(0, "y"), Src(1, "zzzz"), Src(1, "xxxx")})
        .Op(MIN, {Dst(0, "z"), Src(1, "yyyy"), Src(1, "zzzz")})
        .Op(MAX, {Dst(0, "w"), Src(1, "wwww", kAbs), Src(1, "yyyy")})),
        {0.5f, 0.25f, 0.25f, 1}, {0.5f, 0.25f, 0.25f, 1}});
    c.push_back({"float", Finish(Begin()
        .Op(MOV, {Dst(1, "xyzw"), Imm(0.5f, 0.25f, 0.125f, -2.0f)})
        .Op(EXP, {Dst(0, "x"), Src(1, "wwww")})                                  // 2^-2
        .Op(LOG, {Dst(0, "y"), Src(1, "yyyy")})                                  // -2
        .Op(MAD, {Dst(0, "y"), Src(0, "yyyy", kNeg), Src(1, "yyyy"), Src(1, "zzzz")}) // 0.625
        .Op(DP3, {Dst(0, "z"), Src(1, "xyzw"), Imm(0.5f, 0.5f, 1.0f, 9.0f)})     // 0.5
        .Op(DP4, {Dst(0, "w"), Src(1, "xyzw"), Imm(1.0f, 1.0f, 1.0f, -0.0625f)})), // 1
        {0.25f, 0.625f, 0.5f, 1}, {0.25f, 0.625f, 0.5f, 1}});
    // the texel at 10.5, 20.5, then the one an offset of (-3, 5) away, through a swizzle
    c.push_back({"sample_l", Finish(Begin()
        .Op(MOV, {Dst(1, "xyzw"), Imm(10.5f / 96, 20.5f / 64, 0, 0)})
        .Op(SAMPLE_L, {Dst(0, "xyzw"), Src(1, "xyxx"), tex, smp, Imm1(0)}, 0, {0x800000C2u, 0x00155543u})
        .Op(SAMPLE_L, {Dst(0, "zw"), Src(1, "xyxx"), Operand(Swizzle("zwxy") | 7 << 12, 0, {0}), smp,
                       Src(1, "zzzz")},
            0, {0x80000001u | 13u << 9 | 5u << 13, 0x800000C2u, 0x00155543u})),
        {10 / 255.f, 20 / 255.f, 7 / 255.f, 25 / 255.f}, {10 / 255.f, 20 / 255.f, 7 / 255.f, 25 / 255.f}});
    c.push_back({"resinfo", Finish(Begin()
        .Op(RESINFO, {Dst(1, "xyzw"), Imm1(0), tex}, 0, {0x800000C2u, 0x00155543u})
        .Op(MUL, {Dst(0, "xyzw"), Src(1, "xyzw"), Imm(1 / 255.f, 1 / 255.f, 1, 1 / 255.f)})),
        {96 / 255.f, 64 / 255.f, 0, 1 / 255.f}, {96 / 255.f, 64 / 255.f, 0, 1 / 255.f}});
    // each thread writes its x and 7, and reads its neighbour's after the barrier
    c.push_back({"groupshared", Finish(Begin(true)
        .Op(IMAD, {Dst(1, "x"), GroupThreadId("yyyy"), Imm1(8), GroupThreadId("xxxx")})
        .Op(AND, {Dst(1, "y"), GroupThreadId("xxxx"), Imm1(1)})
        .Op(MOV, {Dst(1, "z"), Imm1(4)})
        .Op(STORE_STRUCTURED, {tgsm(Mask("x")), Src(1, "xxxx"), Imm1(0), Src(1, "yyyy")})
        .Op(STORE_STRUCTURED, {tgsm(Mask("x")), Src(1, "xxxx"), Src(1, "zzzz"), Imm1(Bits(0.5f))})
        .Op(SYNC, {}, 3)
        .Op(IADD, {Dst(2, "x"), GroupThreadId("xxxx"), Imm1(1)})
        .Op(AND, {Dst(2, "x"), Src(2, "xxxx"), Imm1(7)})
        .Op(IMAD, {Dst(2, "x"), GroupThreadId("yyyy"), Imm1(8), Src(2, "xxxx")})
        .Op(LD_STRUCTURED, {Dst(3, "xy"), Src(2, "xxxx"), Imm1(0), tgsm(Swizzle("xyxx"))})
        .Op(UTOF, {Dst(0, "x"), Src(3, "xxxx")})
        .Op(LD_STRUCTURED, {Dst(0, "z", kHalf), Src(2, "xxxx"), Src(1, "zzzz"), tgsm(Swizzle("xxxx"))})
        .Op(MOV, {Dst(0, "yw"), Src(3, "yyyy")})
        .Op(MOV, {Dst(0, "z"), Src(0, "zzzz", kHalf)})),
        {1, 0.5f, 0.5f, 0.5f}, {0, 0.5f, 0.5f, 0.5f}});
    return c;
}

} // namespace PSXR::VR::FrameGen::Test
