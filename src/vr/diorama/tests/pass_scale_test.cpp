// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: pass_scale.h (the resolution of the layers' copy) and eye_rect.h (the part of the
// eye images drawn), with the Frame's numbers.

#include <cmath>
#include <cstdio>

#include "vr/diorama/eye_rect.h"
#include "vr/diorama/pass_scale.h"

namespace {

using namespace PSXR::VR::Diorama;

int g_failed = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                   \
            g_failed++;                                                                            \
        }                                                                                          \
    } while (0)

using Mat = std::array<float, 16>;

// An eye at (x, 0, 0) looking down -z, the screen `dist` metres ahead of the head.
Mat Eye(const std::array<float, 4>& fov, float x, float dist) {
    const float l = std::tan(fov[0]), r = std::tan(fov[1]), u = std::tan(fov[2]), d = std::tan(fov[3]);
    Mat m{};
    m[0] = 2.0f / (r - l);
    m[5] = 2.0f / (u - d);
    m[8] = (r + l) / (r - l);
    m[9] = (u + d) / (u - d);
    m[10] = m[14] = 0.0f;
    m[11] = -1.0f;
    m[12] = m[0] * -x + m[8] * -dist;
    m[13] = m[9] * -dist;
    m[15] = dist;
    return m;
}

} // namespace

int main() {
    // The sizes of the Frame's log (Castlevania and Tokimeki Memorial at 4x).
    CHECK(PictureScale(1280, 896, 4) == 4);
    CHECK(PictureScale(2560, 1792, 4) == 4); // 640x448, interlaced
    CHECK(PictureScale(1460, 896, 4) == 4);
    CHECK(PictureScale(1280, 896, 3) == 1);  // the core hasn't taken the new factor yet
    CHECK(PictureScale(320, 224, 4) == 1);
    CHECK(PictureScale(1280, 896, 0) == 1);
    CHECK(PassScale(4, false, 320, 700, false) == 1);
    CHECK(PassScale(4, true, 320, 0, false) == 4);
    CHECK(PassScale(4, true, 320, 700, false) == 2);  // the Frame's eye: 1728 wide, a 60 degree screen
    CHECK(PassScale(4, true, 320, 1300, false) == 4); // PC VR, or a cinema's screen
    CHECK(PassScale(3, true, 320, 700, false) == 3);
    CHECK(PassScale(8, true, 640, 700, false) == 1);
    // The Frame: Castlevania, 256 wide on a screen of 816 eye pixels.
    CHECK(PassScale(4, true, 256, 816, false) == 4);
    CHECK(PassScale(4, true, 256, 816, true) == 2);
    CHECK(PassScale(8, true, 256, 816, true) == 2);
    CHECK(PassScale(4, true, 256, 392, true) == 2);  // its default screen: not 1x
    CHECK(PassScale(3, true, 480, 533, true) == 1);  // a PSP picture there: 1.1 eye pixels each
    CHECK(PassScale(3, true, 480, 816, true) == 1);  // and on a larger one: 3x is the next step
    CHECK(PassScale(3, true, 480, 816, false) == 3);
    CHECK(PassScale(3, true, 256, 392, true) == 3);  // PS1 at 3x: 768x672, not too large
    CHECK(PassScale(3, true, 480, 1300, true) == 3);
    CHECK(PassScale(4, true, 256, 1300, true) == 4); // a large screen
    CHECK(PassScale(4, true, 320, 0, true) == 4);
    CHECK(PassScale(4, false, 320, 816, true) == 1);
    DetailGate gate;
    gate.Note(DetailGate::kBlocks);
    CHECK(!gate.Detail());
    gate.Note(DetailGate::kBlocks + 1);
    CHECK(gate.Detail());
    for (uint32_t i = 0; i < DetailGate::kHoldPasses; i++) {
        CHECK(gate.Detail());
        gate.Note(0);
    }
    CHECK(!gate.Detail());

    // The Frame's eye, a 1.6 x 1.2 m screen at 1.5 m, 6 layers 0.2 m deep.
    const std::array<float, 4> fov{-0.94f, 0.80f, 0.90f, -0.90f};
    constexpr uint32_t kW = 1728, kH = 2160;
    for (const float radius : {0.0f, 1.5f}) {
        const Mat m = Eye(fov, -0.032f, 1.5f);
        const EyeRect r = CoveredRect(m, 1.6f, 1.2f, radius, 1.5f, -0.255f, 0.012f, kW, kH);
        CHECK(r.width < kW && r.height < kH && r.width % 16 == 0 && r.height % 16 == 0);
        const auto part = RectFov(fov, r, kW, kH);
        // Every corner of every layer is inside, and lands on the same pixel through the part's own
        // field of view as in the whole eye image.
        const Mat p = Eye(part, -0.032f, 1.5f);
        for (const float z : {-0.255f, -0.1f, 0.0f, 0.012f}) {
            const float window = (1.5f - z) / 1.5f;
            for (const float u : {-1.0f, 1.0f}) {
                for (const float v : {-1.0f, 1.0f}) {
                    const auto at = Common::Diorama::CurvedDioramaPoint(
                        u, v, radius > 0.0f ? 1.6f : 1.6f * window, 1.2f * window, radius, z);
                    const auto pixel = [&](const Mat& mat, uint32_t w, uint32_t h) {
                        float c[4];
                        for (int row = 0; row < 4; row++) {
                            c[row] = mat[row] * at[0] + mat[4 + row] * at[1] + mat[8 + row] * at[2] + mat[12 + row];
                        }
                        return std::array<float, 2>{(c[0] / c[3] * 0.5f + 0.5f) * static_cast<float>(w),
                                                    (-c[1] / c[3] * 0.5f + 0.5f) * static_cast<float>(h)};
                    };
                    const auto a = pixel(m, kW, kH), b = pixel(p, r.width, r.height);
                    CHECK(b[0] >= 0 && b[0] <= static_cast<float>(r.width) && b[1] >= 0 &&
                          b[1] <= static_cast<float>(r.height));
                    CHECK(std::abs(a[0] - static_cast<float>(r.x) - b[0]) < 0.02f);
                    CHECK(std::abs(a[1] - static_cast<float>(r.y) - b[1]) < 0.02f);
                }
            }
        }
        std::printf("radius %.1f m: %ux%u of %ux%u, %.0f %% of the pixels\n", radius, r.width, r.height,
                    kW, kH, 100.0 * r.width * r.height / (kW * kH));
    }
    // A screen as wide as the view, beside the head at its ends: the whole eye.
    const EyeRect all = CoveredRect(Eye(fov, 0, 0.5f), 4.0f, 3.0f, 0.5f, 0.5f, -0.1f, 0.0f, kW, kH);
    CHECK(all.x == 0 && all.y == 0 && all.width == kW && all.height == kH);
    std::printf("pass_scale_test: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed ? 1 : 0;
}
