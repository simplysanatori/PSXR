// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Dynamic Resolution as the session feeds it (display_period.h, dynamic_res.cpp, Azahar's
// controller with its standalone rules), over the Steam Frame's own seconds: Dragon Quest VIII in
// Immersive, 2026-12-22 (frame-test-3/launch.log, 324 to 352 s). It stayed at 4x all that time.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "vr/settings_keys.h"
#include "vr/display_period.h"
#include "vr/dynamic_res.h"
#include "vr/dynamic_resolution_link.h"

namespace {

using namespace PSXR::VR;

int g_failed = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                   \
            g_failed++;                                                                            \
        }                                                                                          \
    } while (0)

/// A second of the log at 4x: GPU ms a picture, pictures, frames, the runtime's period, the
/// headset's frames.
struct LogSecond {
    double gpu_ms;
    int pictures, frames;
    double period_ms;
    int display;
};
const LogSecond kDq8[] = {
    {6.97, 87, 101, 8.33, 95},   {10.00, 70, 75, 8.33, 73},   {10.49, 69, 69, 16.67, 67},
    {10.91, 64, 64, 16.67, 62},  {11.38, 63, 63, 16.67, 61},  {12.79, 61, 61, 16.67, 61},
    {11.40, 66, 66, 16.67, 66},  {10.74, 67, 67, 16.67, 65},  {8.41, 72, 88, 8.33, 89},
    {2.04, 73, 120, 8.33, 120},  {1.30, 120, 120, 8.33, 120}, {1.32, 121, 121, 8.33, 121},
    {1.45, 121, 123, 8.33, 120}, {2.57, 19, 27, 8.33, 91},    {63.97, 16, 22, 8.33, 30},
    {34.70, 25, 25, 8.33, 28},   {34.22, 25, 25, 41.67, 25},  {34.04, 25, 25, 41.67, 26},
    {33.85, 25, 25, 41.67, 26},  {34.85, 25, 25, 41.67, 26},  {33.37, 26, 26, 41.67, 26},
    {31.34, 27, 27, 41.67, 27},  {35.23, 24, 24, 33.33, 37},  {35.63, 24, 24, 41.67, 32},
    {34.77, 25, 25, 41.67, 32},  {34.60, 25, 25, 8.33, 39},   {35.32, 24, 24, 41.67, 26},
    {28.85, 25, 25, 41.67, 52}};
constexpr int kFirstBad = 14; // the second at 338 s

/// What a lower factor cost there, as a share of 4x: 18 to 23 ms at 3x (358 to 374 s), 14 to 19 at
/// 2x (430 to 437 s), 11 to 12 at 1x (391 to 396 s).
double Share(int factor) {
    return factor >= 4 ? 1.0 : factor == 3 ? 0.58 : factor == 2 ? 0.47 : 0.34;
}

int Drawn(int ceiling) {
    return std::max(1, ceiling - DynamicResolution::Drop());
}

void Second(DisplayPeriod& period, const LogSecond& s, int ceiling, bool own_period) {
    const int drawn = Drawn(ceiling);
    DynamicRes::NoteFactor(true, 2, ceiling, drawn, 0, 8);
    for (int i = 0; i < s.frames; i++) {
        DynamicRes::NoteGameFrame(i < s.pictures);
    }
    for (int i = 0; i < s.pictures; i++) {
        DynamicRes::NoteGameGpu(s.gpu_ms * Share(drawn));
    }
    const auto raw = static_cast<int64_t>(s.period_ms * 1e6);
    for (int i = 0; i < s.display; i++) {
        period.Note(raw);
    }
    const double ms = static_cast<double>(own_period ? period.Ns() : raw) / 1e6;
    DynamicRes::NoteSecond(1.0, static_cast<uint32_t>(s.display), ms, true, 0);
}

/// The factor drawn after each second.
std::vector<int> Replay(const char* game, bool own_period) {
    DisplayPeriod period;
    DynamicRes::SetGame(game); // nothing remembered for it: from 4x
    std::vector<int> drawn;
    for (const LogSecond& s : kDq8) {
        Second(period, s, 4, own_period);
        drawn.push_back(Drawn(4));
    }
    return drawn;
}

void Print(const char* name, const std::vector<int>& drawn) {
    std::printf("%s:", name);
    for (const int f : drawn) {
        std::printf(" %d", f);
    }
    std::printf("\n");
}

} // namespace

int main(int argc, char** argv) {
    // The desktop build with the Frame's rules, or PC VR's ("pc").
    const bool pc = argc > 1 && std::string(argv[1]) == "pc";
#ifndef _WIN32
    setenv("PSXR_STANDALONE", pc ? "0" : "1", 1);
#endif
    CHECK(PSXR::VR::Keys::DynamicResolutionDefault() == !pc); // on by default on the headsets only
    {
        DisplayPeriod p;
        constexpr int64_t k120 = 8'333'333;
        CHECK(p.Note(k120) == k120);
        for (const int n : {2, 5, 4, 3, 1}) { // frames missed
            for (int i = 0; i < 200; i++) {
                CHECK(p.Note(n * k120 + 1000) == k120);
            }
        }
        for (int i = 0; i < DisplayPeriod::kOtherFrames - 1; i++) { // the system goes to 90 Hz
            CHECK(p.Note(11'111'111) == k120);
        }
        CHECK(p.Note(11'111'111) == 11'111'111);
        CHECK(p.Note(k120) == 11'111'111);
        CHECK(p.Note(k120) == 11'111'111);
        CHECK(p.Note(k120) == k120); // and back up
        p.Reset(60.0);               // asked for: a multiple of the one before
        CHECK(p.Note(16'666'667) == 16'666'667);
        p.Reset(90.0); // reported, but the display stays at 120 (the Frame's runtime)
        for (int i = 0; i < 3; i++) {
            p.Note(k120);
        }
        CHECK(p.Ns() == k120);
    }

    DynamicRes::Start(""); // no folder: levels are remembered in memory alone
    DynamicRes::NoteFactor(true, 2, 4, 4, 0, 8);
    Print("the runtime's period (as it was)", Replay("dq8 as it was", false));
    const std::vector<int> now = Replay("dq8", true);
    Print("the display's own               ", now);
    if (pc) {
        CHECK(now[kFirstBad + 8] <= 3); // PC VR's rules: five bad seconds, a step at a time
    } else {
        // 10 to 13 ms of an 8.3 ms refresh: five bad seconds are enough (it never stepped).
        CHECK(now[8] <= 3);
        // 64 ms, then 35: under half the headset's frames, it halves the factor at once.
        CHECK(now[kFirstBad] <= 2);
        CHECK(now.back() == 1);
    }

    // The level remembered for a game holds while its switches come in at the start (Immersive
    // moves the ceiling), and goes when the player sets another Internal Resolution.
    DynamicRes::SetGame("another");
    DynamicRes::SetGame("dq8");
    DisplayPeriod period;
    period.Note(8'333'333);
    const LogSecond light{3.0, 60, 60, 8.33, 120};
    DynamicRes::NoteFactor(true, 2, 2, 2, 0, 8);
    DynamicRes::NoteFactor(true, 2, 4, 4, 0, 8);
    Second(period, light, 4, true);
    const int remembered = Drawn(4);
    std::printf("the game again: %dx\n", remembered);
    CHECK(remembered == now.back());
    DynamicRes::NoteFactor(true, 2, 2, 1, 0, 8); // Immersive off
    DynamicRes::NoteFactor(true, 2, 4, 1, 0, 8); // and on, in the game
    Second(period, light, 4, true);
    CHECK(Drawn(4) == remembered);
    DynamicRes::NoteFactor(true, 3, 4, 1, 0, 8); // Internal Resolution 3x
    CHECK(DynamicResolution::Drop() == 0);
    DynamicRes::Stop();
    std::printf("dynamic_res_test: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed ? 1 : 0;
}
