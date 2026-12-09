// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Flat 3D's regions in the window (flat_presenter.h Regions).

#include "vr/flat/flat_presenter.h"
#include "vr/settings_keys.h"

#include <cmath>
#include <cstdio>

using namespace PSXR::VR;

namespace {
int failed = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    failed += ok ? 0 : 1;
}
bool Near(float a, float b) {
    return std::fabs(a - b) < 1e-4f;
}
} // namespace

int main() {
    float r[2][4];
    Flat::Layout off;
    // 4:3 in 1600x900: pillarboxed, one region.
    Check(Flat::Regions(off, true, 4.0f / 3.0f, 1600, 900, r) == 1, "Off shows one eye");
    Check(Near(r[0][2], (900.0f * 4.0f / 3.0f) / 1600.0f) && Near(r[0][3], 1.0f) &&
              Near(r[0][0], (1.0f - r[0][2]) / 2.0f),
          "Off: 4:3 pillarboxed in 16:9");
    Flat::Layout sbs{Keys::kFlat3DSideBySide, false};
    Check(Flat::Regions(sbs, true, 4.0f / 3.0f, 1600, 600, r) == 2, "Side-by-Side two eyes");
    Check(Near(r[0][0], 0.0f) && Near(r[0][2], 0.5f) && Near(r[1][0], 0.5f) && Near(r[0][3], 1.0f),
          "Side-by-Side: 8:3 fills 1600x600, left eye on the left");
    Check(Flat::Regions(sbs, false, 4.0f / 3.0f, 1600, 600, r) == 1, "Side-by-Side of a mono picture: one");
    Flat::Layout half{Keys::kFlat3DHalfSideBySide, true};
    Check(Flat::Regions(half, true, 4.0f / 3.0f, 800, 600, r) == 2, "Half Side-by-Side two eyes");
    Check(Near(r[1][0], 0.0f) && Near(r[0][0], 0.5f) && Near(r[0][2], 0.5f) && Near(r[0][3], 1.0f),
          "Half Side-by-Side, Swap Eyes: right eye on the left, 4:3 box");
    std::printf("%d failed\n", failed);
    return failed ? 1 : 0;
}
