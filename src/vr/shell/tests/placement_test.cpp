// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PSXR: the kept screen placements, with a file 0.1.0 wrote under a system with a decimal comma.

#include <cmath>
#include <cstdio>

#include "vr/shell/screen_rig.h"

using namespace FrameXr::Input::ScreenRig;

int main() {
    PlacementFile dotted, comma;
    dotted.Parse("00000000000000ab main 0.500 1.250 -2.000 0.0000 0.0000 0.0000 1.0000 1.500\n");
    comma.Parse("00000000000000ab main 0,500 1,250 -2,000 0,0000 0,0000 0,0000 1,0000 1,500\n");
    const auto slots = comma.Get(0xab);
    const bool ok = slots && std::fabs(slots->main.position.y - 1.25f) < 1e-4f &&
                    std::fabs(slots->main_scale - 1.5f) < 1e-4f && comma.Format() == dotted.Format();
    std::printf("placement_test: %s\n", ok ? "all passed" : "FAILED");
    return ok ? 0 : 1;
}
