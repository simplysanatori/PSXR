// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Optimize where a console's Internal Resolution goes over Azahar's 8x (vr_shared patch 0070).

#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "frame_xr/optimize_probe.h"
#include "vr/stereo/immersive_resolution.h"

using namespace FrameXr::Optimize;

namespace {
std::vector<Sample> Play(int factor, double gpu_ms) {
    Sample s;
    s.display_frames = 120;
    s.period_ms = 1000.0 / 120.0;
    s.emu_frames = 60;
    s.emu_gpu_ms = gpu_ms;
    s.xr_draws = 120;
    s.factor = factor;
    return std::vector<Sample>(kSeconds, s);
}
} // namespace

TEST_CASE("Optimize: PS1 at 12x with room stays over 8x", "[optimize]") {
    const Plan p = Decide(Play(12, 1.0), 0, 16);
    CHECK(p.factor == 13);
    CHECK(p.setting == 13);
    CHECK_FALSE(p.seed);
}

TEST_CASE("Optimize: never over the console's highest", "[optimize]") {
    CHECK(Decide(Play(16, 1.0), 0, 16).setting == 16);
    CHECK(Decide(Play(10, 1.0), 0, 10).setting == 10);
    CHECK(Decide(Play(8, 1.0), 0, 8).setting == 8);
}

TEST_CASE("Optimize: its ceilings are PSXR's", "[optimize]") {
    for (int s = 1; s <= 16; ++s) {
        CHECK(CeilingOf(s, 2) == PSXR::VR::ImmersiveResolution(s, true, false));
        CHECK(CeilingOf(s, 0) == PSXR::VR::ImmersiveResolution(s, false, false));
        CHECK(CeilingOf(SettingFor(s, 0), 0) == s);
    }
    CHECK(SettingFor(12, 2) == 12);
}
