// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "frame_xr/optimize_probe.h"

using namespace FrameXr::Optimize;

namespace {
Sample Second(int factor, double gpu_ms, double pass_ms, double period_ms = 1000.0 / 120.0,
              uint32_t game = 60, uint32_t draws = 120, uint32_t repeats = 0) {
    Sample s;
    s.display_frames = 120;
    s.period_ms = period_ms;
    s.emu_frames = game;
    s.emu_gpu_ms = gpu_ms;
    s.xr_pass_ms = pass_ms;
    s.xr_draws = draws;
    s.xr_repeats = repeats;
    s.factor = factor;
    return s;
}
std::vector<Sample> Seconds(const Sample& s) {
    return std::vector<Sample>(kSeconds, s);
}
} // namespace

TEST_CASE("Optimize: the setting whose ceiling is the factor", "[frame_xr][optimize]") {
    for (int f = 1; f <= 8; ++f) {
        CHECK(SettingFor(f, 0) == f); // quads, Quest: the setting is the factor
    }
    CHECK(SettingFor(5, 2) == 3);
    CHECK(CeilingOf(3, 2) == 5);
    CHECK(SettingFor(8, 2) == 6); // 6, 7 and 8 all draw 8x: the lowest leaves the most room
    CHECK(CeilingOf(6, 2) == 8);
    CHECK(CeilingOf(7, 2) == 8);
    CHECK(CeilingOf(8, 2) == 8);
    CHECK(SettingFor(3, 2) == 1);
    // 2x in an immersive mode: no setting draws it; 1x, with 2x as the game's level.
    CHECK(SettingFor(2, 2) == 1);
    CHECK(CeilingOf(1, 2) == 3);
    const Plan p = Decide(Seconds(Second(3, 9.0, 1.0)), 2);
    CHECK(p.factor == 2);
    CHECK(p.setting == 1);
    CHECK(p.seed);
}

TEST_CASE("Optimize: report 106's Kid Icarus at 60 FPS and 120 Hz", "[frame_xr][optimize]") {
    // 5x: 8-11 ms of the emulator's GPU time a game frame, 7-32 of 120 refreshes shown again.
    const Plan five = Decide(Seconds(Second(5, 10.0, 1.0, 1000.0 / 120.0, 60, 120, 15)), 2);
    REQUIRE(five.measured);
    CHECK(five.factor == 3);
    CHECK(five.setting == 1);
    CHECK_FALSE(five.seed);
    CHECK(five.load_ms <= kLoadShare * five.period_ms);
    // 3x: 5-6 ms and 0-3 repeats: it stays (4x would not fit).
    const Plan three = Decide(Seconds(Second(3, 5.5, 1.0, 1000.0 / 120.0, 60, 120, 1)), 2);
    CHECK(three.factor == 3);
}

TEST_CASE("Optimize: room goes up one step at most, repeats stop it", "[frame_xr][optimize]") {
    const Plan light = Decide(Seconds(Second(4, 2.0, 0.5, 1000.0 / 90.0, 30, 90, 0)), 0);
    CHECK(light.factor == 5);
    CHECK(light.setting == 5);
    const Plan top = Decide(Seconds(Second(8, 1.0, 0.5, 1000.0 / 90.0, 30, 90, 0)), 2);
    CHECK(top.factor == 8);
    CHECK(top.setting == 6);
    // 8x packed is drawn at 7x anyway (XrLayerLimit): not worth its GPU time.
    const Plan capped = Decide(Seconds(Second(7, 1.0, 0.5, 1000.0 / 90.0, 30, 90, 0)), 2, 7);
    CHECK(capped.factor == 7);
    CHECK(capped.setting == 5);
    const Plan over = Decide(Seconds(Second(8, 9.0, 0.5, 1000.0 / 90.0, 30, 90, 12)), 2, 7);
    CHECK(over.factor <= 7);
    // Room by the GPU's time, but refreshes already shown again: not up.
    const Plan held = Decide(Seconds(Second(4, 2.0, 0.5, 1000.0 / 90.0, 30, 90, 4)), 0);
    CHECK(held.factor == 4);
}

TEST_CASE("Optimize: without the GPU's time, the symptoms", "[frame_xr][optimize]") {
    const Plan bad = Decide(Seconds(Second(5, 0.0, 0.0, 1000.0 / 120.0, 60, 120, 12)), 2);
    CHECK_FALSE(bad.measured);
    CHECK(bad.factor == 4);
    CHECK(bad.setting == 2);
    const Plan fine = Decide(Seconds(Second(5, 0.0, 0.0, 1000.0 / 120.0, 60, 120, 0)), 2);
    CHECK(fine.factor == 5);
    Sample late = Second(4, 0.0, 0.0, 1000.0 / 120.0, 30, 0, 0);
    late.late_releases = 5;
    CHECK(Decide(Seconds(late), 0).factor == 3);
}

TEST_CASE("Optimize: seconds at two factors are put at the last one", "[frame_xr][optimize]") {
    std::vector<Sample> s(5, Second(5, 10.0, 1.0));
    for (int i = 0; i < 5; ++i) {
        s.push_back(Second(4, GpuAt(10.0, 5, 4), 1.0));
    }
    const Plan p = Decide(s, 0);
    CHECK(p.from == 4);
    CHECK(p.gpu_ms == GpuAt(10.0, 5, 4));
}

TEST_CASE("Optimize: the probe's seconds", "[frame_xr][optimize]") {
    Probe probe;
    CHECK(probe.Note(Second(4, 3.0, 1.0), 7) == Probe::Step::Idle);
    probe.Start(7);
    // The settle seconds after the press.
    for (int i = 0; i < kSettleSeconds; ++i) {
        CHECK(probe.Note(Second(4, 3.0, 1.0), 7) == Probe::Step::Measuring);
    }
    CHECK(probe.Percent() == 0);
    CHECK(probe.Note(Second(4, 3.0, 1.0), 7) == Probe::Step::Measuring);
    CHECK(probe.Percent() == 10);
    // A pause is not judged, and settles again after.
    Sample paused = Second(4, 0.0, 0.0);
    paused.emu_frames = 0;
    CHECK(probe.Note(paused, 7) == Probe::Step::Measuring);
    for (int i = 0; i < kSettleSeconds; ++i) {
        probe.Note(Second(4, 3.0, 1.0), 7);
    }
    CHECK(probe.Seconds().size() == 1);
    // A new factor (Dynamic Resolution stepped) settles too.
    for (int i = 0; i < kSettleSeconds; ++i) {
        probe.Note(Second(3, 3.0, 1.0), 7);
    }
    CHECK(probe.Seconds().size() == 1);
    Probe::Step step = Probe::Step::Measuring;
    while (step == Probe::Step::Measuring) {
        step = probe.Note(Second(3, 3.0, 1.0), 7);
    }
    CHECK(step == Probe::Step::Done);
    CHECK(probe.Seconds().size() == static_cast<std::size_t>(kSeconds));
    CHECK_FALSE(probe.Running());

    SECTION("another game stops it") {
        probe.Start(7);
        CHECK(probe.Note(Second(4, 3.0, 1.0), 8) == Probe::Step::Stopped);
        CHECK_FALSE(probe.Running());
    }
    SECTION("too little play stops it") {
        probe.Start(7);
        Probe::Step last = Probe::Step::Measuring;
        for (int i = 0; i <= kGiveUpSeconds && last == Probe::Step::Measuring; ++i) {
            last = probe.Note(paused, 7);
        }
        CHECK(last == Probe::Step::Stopped);
    }
}
