// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Z-Buffer 3D's maths (vr_depth_shift.h, Azahar VR's) and the passes' numbers
// (DepthShiftPushFor): the shift of a depth, the eyes' split by Dominant Eye, HUD Depth,
// Convergence, the IPD / screen width limit, Window Parallax's follow.

#include <cmath>
#include <cstdio>

#include "vr/stereo/depth_shift_pass.h"
#include "vr/stereo/vr_depth_shift.h"

namespace {

int g_failed = 0;
const char* g_name = "";

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, g_name, #cond); \
            g_failed++;                                                                   \
        }                                                                                 \
    } while (0)

bool Near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

using namespace PSXR::VR;
namespace DS = PSXR::VR::DepthShift;

void Shifts() {
    g_name = "shifts";
    CHECK(Near(DS::ShiftPixels(100, 1000.0f), 22.0f));
    CHECK(Near(DS::ShiftPixels(50, 640.0f), 7.04f));
    CHECK(Near(DS::ShiftPixels(250, 1000.0f), 22.0f)); // held at 100%
    // Z: 0 at the convergence, 1 far (sky), held at -1.5 near; the near plane is a layer.
    CHECK(Near(DS::ShiftOf(0.4f, 0.4f), 0.0f));
    CHECK(Near(DS::ShiftOf(0.0f, 0.4f), 1.0f));
    CHECK(Near(DS::ShiftOf(0.2f, 0.4f), 0.5f));
    CHECK(Near(DS::ShiftOf(0.99f, 0.2f), -1.5f));
    CHECK(Near(DS::ShiftOf(0.3f, 0.0f), 1.0f)); // no convergence: all far
    CHECK(Near(DS::PixelShift(1.0f, 0.4f, DS::kSkyBand), 0.0f));
    CHECK(Near(DS::Nearness(0.25f, false), 0.75f) && Near(DS::Nearness(0.25f, true), 0.25f));
    CHECK(DS::Reversed(0.0f) && !DS::Reversed(1.0f));
    // W (linear): 1 - u_c / u.
    CHECK(Near(DS::ShiftOfW(0.5f, 0.25f), 0.5f));
    CHECK(Near(DS::ShiftOfW(0.25f, 0.25f), 0.0f));
    CHECK(Near(DS::ShiftOfW(0.1f, 0.25f), -1.5f));
    CHECK(Near(DS::PixelShiftW(0.0f, 0.25f), 0.0f)); // a flat 2D layer
    float samples[] = {0.0f, 0.3f, 0.5f, 1.0f};
    CHECK(Near(DS::NearestOf(samples, DS::kSkyBand), 0.5f));
    // The eased convergence lets go after 30 empty frames.
    DS::ConvergenceEase ease;
    CHECK(Near(ease.Add(0.4f, true), 0.4f));
    CHECK(Near(ease.Add(0.6f, true), 0.4f * 0.85f + 0.6f * 0.15f));
    for (int i = 0; i < 29; i++) {
        ease.Add(0.0f, false);
    }
    CHECK(ease.value > 0.0f);
    ease.Add(0.0f, false);
    CHECK(ease.value == 0.0f);
}

void Eyes() {
    g_name = "eyes";
    using DE = DS::DominantEye;
    for (DE d : {DE::Balanced, DE::Left, DE::Right}) {
        CHECK(Near(DS::EyeFactor(true, d) - DS::EyeFactor(false, d), 2.0f)); // the same 3D
    }
    CHECK(DS::EyeFactor(false, DE::Left) == 0.0f);
    CHECK(DS::EyeFactor(true, DE::Right) == 0.0f);
    CHECK(Near(DS::HudDepthShiftNdc(50, true), 0.03f));
    CHECK(Near(DS::HudDepthShiftNdc(-50, true), -0.03f));
    CHECK(Near(DS::HudDepthShiftNdc(25, false), -0.015f));
    CHECK(Near(DS::HudDepthShiftNdc(99, true), 0.03f)); // held at 50
    CHECK(Near(DS::ConvergenceOffset(100, 1000.0f, true), 15.0f));
    CHECK(Near(DS::ConvergenceOffset(-50, 1000.0f, false), 7.5f));
    CHECK(Near(DS::MaxShift(0.064f, 1.6f), 0.04f));
    CHECK(DS::MaxShift(0.064f, 0.01f) == 1.0f);
    CHECK(Near(DS::UsableIpd(0.2f), 0.064f));
}

void Pushes() {
    g_name = "pushes";
    const PixelRect r{0, 0, 640, 448};
    ZBufferSettings s;
    s.on = true;
    const DepthShiftPush l = DepthShiftPushFor(r, false, false, false, s, 0, 0.0f, 1.0f);
    const DepthShiftPush rr = DepthShiftPushFor(r, false, false, false, s, 1, 0.0f, 1.0f);
    CHECK(Near(l.shift[0], -7.04f) && Near(rr.shift[0], 7.04f));
    CHECK(l.layer[2] == 0.0f && rr.layer[2] == 0.0f); // HUD at the screen
    CHECK(Near(l.map[0], 0.0f) && Near(rr.map[0], -640.0f)); // the right eye's half
    CHECK(Near(l.shift[2], 0.5f) && Near(l.shift[3], 639.5f));
    CHECK(Near(l.src[2], 1.0f) && l.src[3] == 0.0f); // cleared far, not reversed
    // 3D Depth 0: no shift, the same picture in both eyes.
    s.depth_pct = 0;
    CHECK(DepthShiftPushFor(r, false, false, false, s, 0, 0.0f, 1.0f).shift[0] == 0.0f);
    CHECK(DepthShiftPushFor(r, false, false, false, s, 1, 0.0f, 1.0f).shift[0] == 0.0f);
    s.depth_pct = 50;
    // HUD Depth +50: the layers 3% of half the width each way, the scene as before.
    s.hud_depth = 50;
    const DepthShiftPush h = DepthShiftPushFor(r, false, false, false, s, 1, 0.0f, 1.0f);
    CHECK(Near(h.layer[2], 9.6f) && Near(h.shift[0], 7.04f));
    CHECK(Near(DepthShiftPushFor(r, false, false, false, s, 0, 0.0f, 1.0f).layer[2], -9.6f));
    // Easing (strength): the scene's and the HUD's shift scale together; 0 is flat.
    s.strength = 0.5f;
    CHECK(Near(DepthShiftPushFor(r, false, false, false, s, 1, 0.0f, 1.0f).shift[0], 3.52f));
    CHECK(Near(DepthShiftPushFor(r, false, false, false, s, 1, 0.0f, 1.0f).layer[2], 4.8f));
    s.strength = 0.0f;
    CHECK(DepthShiftPushFor(r, false, false, false, s, 1, 0.0f, 1.0f).shift[0] == 0.0f);
    s.strength = 1.0f;
    s.hud_depth = 0;
    // Dominant Eye Left: the left eye unshifted, the right all of it.
    s.dominant = DS::DominantEye::Left;
    CHECK(DepthShiftPushFor(r, false, false, false, s, 0, 0.0f, 1.0f).shift[0] == 0.0f);
    CHECK(Near(DepthShiftPushFor(r, false, false, false, s, 1, 0.0f, 1.0f).shift[0], 14.08f));
    s.dominant = DS::DominantEye::Balanced;
    // Convergence +100: each eye's whole picture 1.5% outwards.
    s.convergence = 100;
    CHECK(Near(DepthShiftPushFor(r, false, false, false, s, 1, 0.0f, 1.0f).more[3], 9.6f));
    CHECK(Near(DepthShiftPushFor(r, false, false, false, s, 0, 0.0f, 1.0f).more[3], -9.6f));
    // The limit: 1.6% apart (64 mm on 4 m) holds 3D Depth and Convergence together.
    const DepthShiftPush lim = DepthShiftPushFor(r, false, false, false, s, 1, 0.0f, 0.016f);
    CHECK(Near(2.0f * lim.shift[0] + 2.0f * lim.more[3], 0.016f * 640.0f, 1e-3f));
    s.convergence = 0;
    // Window Parallax: the head's move moves both eyes, only while on.
    CHECK(Near(DepthShiftPushFor(r, false, false, false, s, 1, 0.5f, 1.0f).shift[0], 7.04f));
    s.parallax = true;
    CHECK(Near(DepthShiftPushFor(r, false, false, false, s, 1, 0.5f, 1.0f).shift[0], 10.56f));
    CHECK(Near(DepthShiftPushFor(r, false, false, false, s, 0, 0.5f, 1.0f).shift[0], -3.52f));
    // PS1's linear depth: W-buffer, the clear value a layer.
    const DepthShiftPush w = DepthShiftPushFor(r, false, true, true, s, -1, 0.0f, 1.0f);
    CHECK(w.layer[3] == 1.0f && w.layer[1] == 1.0f && Near(w.shift[0], 2.0f * 448.0f / 272.0f));
    // Reversed depth: cleared at 0.
    CHECK(DepthShiftPushFor(r, true, false, false, s, 0, 0.0f, 1.0f).src[2] == 0.0f);
}

void Parallax() {
    g_name = "parallax";
    DS::HoloFollow f;
    CHECK(f.Step(0.1f, 0.032f) == 0.0f); // the rest starts where the head is
    float v = 0.0f;
    for (int i = 0; i < 20; i++) {
        v = f.Step(0.132f, 0.032f); // a half eye distance to the right
    }
    CHECK(v > 0.8f && v <= 1.0f);
    for (int i = 0; i < 20; i++) {
        v = f.Step(0.1f - 0.064f, 0.032f); // far to the left: held at -1
    }
    CHECK(v < -0.9f && v >= -1.0f);
    f.Reset();
    CHECK(f.value == 0.0f);
}

} // namespace

int main() {
    Shifts();
    Eyes();
    Pushes();
    Parallax();
    std::printf("%s\n", g_failed ? "FAILED" : "all passed");
    return g_failed ? 1 : 0;
}
