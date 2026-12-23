// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Eye-Tracked Convergence (eye_convergence.h): Azahar's ease, the box round the gaze, the zero
// convergence of both kinds of Geometry 3D, the match's checks, and the follower: from rest, no
// jumps, a blink, the eyes gone, nothing there, the row off.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include "vr/stereo/eye_convergence.h"

namespace {

int g_failed = 0;

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);     \
            g_failed++;                                                              \
        }                                                                            \
    } while (0)

using namespace PSXR::VR::EyeConvergence;
using Mode = Follower::Mode;

constexpr float kDt = 1.0f / 60.0f;

bool Near(float a, float b, float by = 1e-3f) {
    return std::abs(a - b) <= by;
}

void Maths() {
    CHECK(Near(Ease(5), 0.0106f, 1e-4f) && Near(Ease(25), 0.025f, 1e-4f) && Near(Ease(100), 0.25f, 1e-4f));
    CHECK(Near(EaseOver(25, kDt), Ease(25), 1e-4f));
    // Two pictures at 60 a second are one at 30.
    const float k = EaseOver(50, kDt);
    CHECK(Near(1.0f - (1.0f - k) * (1.0f - k), EaseOver(50, 2.0f * kDt), 1e-4f));
    float box[4];
    ProbeRect(0.5f, 0.5f, 0.15f, box);
    CHECK(Near(box[0], 0.35f) && Near(box[3], 0.65f));
    ProbeRect(0.02f, 0.99f, 0.15f, box);
    CHECK(Near(box[0], 0.0f) && Near(box[2], 0.3f) && Near(box[1], 0.7f) && Near(box[3], 1.0f));

    PublishGaze({true, 0.25f, 0.75f});
    CHECK(Gaze().valid && Gaze().u == 0.25f && Gaze().v == 0.75f);
    PublishGaze({});
    CHECK(!Gaze().valid);
    CHECK(!Live());
    SetLive(3.0f);
    CHECK(Live() && *Live() == 3.0f);
    SetLive(std::nullopt);
    CHECK(!Live());
}

void Zero() {
    // PS1, PSP: 100 is 1.5 % of the width each eye, 3 % between them.
    Geometry g{Geometry::Kind::Offset, 0.0f, 0.022f, 100.0f};
    CHECK(Near(ZeroAt(g, 0.0f, 0.015f), -50.0f, 0.01f));
    CHECK(Near(ZeroAt(g, -50.0f, 0.0f), -50.0f));
    CHECK(Near(ZeroAt(g, 40.0f, -0.003f), 50.0f, 0.01f));
    // PS2 (tfx.glsl): apart = far * (1 - nearness * 4^(-c / 100)).
    g = {Geometry::Kind::Depth, 0.0f, 0.02f, 100.0f};
    const auto apart = [&](float nearness, float c) {
        return g.far_shift * (1.0f - nearness * std::pow(4.0f, -c / 100.0f));
    };
    // Below the player's (0): the world as it is, moved nearer.
    const auto drawn = [&](float nearness, float c) {
        return c >= 0.0f ? apart(nearness, c) : apart(nearness, 0.0f) + g.far_shift * c / 100.0f;
    };
    for (const float nearness : {0.0f, 0.06f, 0.3f, 1.0f, 2.5f}) {
        for (const float c : {-40.0f, 0.0f, 70.0f}) {
            const float zero = ZeroAt(g, c, drawn(nearness, c));
            CHECK(zero >= -100.01f && Near(drawn(nearness, zero), 0.0f, 1e-5f));
            CHECK(Near(ApartAt(g, c, drawn(nearness, c), c + 60.0f), drawn(nearness, c + 60.0f), 1e-5f));
        }
    }
    CHECK(std::isfinite(ZeroAt(g, 0.0f, 0.5f))); // farther than the far plane: held
}

void Match() {
    std::array<float, kMatchSteps> cost;
    const auto valley = [&](float at, float floor) {
        for (int i = 0; i < kMatchSteps; i++) {
            cost[static_cast<size_t>(i)] =
                floor + 0.2f * std::min(1.0f, std::abs(static_cast<float>(i) - at) / 12.0f);
        }
    };
    float d = 9.0f;
    valley(80.0f, 0.01f);
    CHECK(BestMatch(cost.data(), 0.1f, &d) && Near(d, MatchDisparity(80.0f), 1e-4f));
    CHECK(!BestMatch(cost.data(), 0.002f, &d)); // one flat colour
    valley(0.0f, 0.01f);
    CHECK(!BestMatch(cost.data(), 0.1f, &d)); // at the end of what is looked over
    valley(80.0f, 0.5f);
    CHECK(!BestMatch(cost.data(), 0.1f, &d)); // nothing fits
    valley(80.0f, 0.01f);
    cost[30] = 0.01f;
    CHECK(!BestMatch(cost.data(), 0.1f, &d)); // it fits twice: a repeating pattern
    cost.fill(-1.0f);
    CHECK(!BestMatch(cost.data(), 0.1f, &d));
}

void DepthFollow() {
    Follower f;
    const Geometry none;
    Probe near{true, true, true, false, 0.8f, 0.4f}, rest{true, false, false, false, 0.0f, 0.4f};
    f.Step(Mode::Depth, false, true, kDt, 25, none, nullptr);
    CHECK(f.AtRest() && !f.Following());
    // From the middle's depth, at the speed, no step larger than the ease.
    float last = 0.4f;
    for (int i = 0; i < 28; i++) { // 0.975^28: half way
        f.Step(Mode::Depth, true, true, kDt, 25, none, &near);
        CHECK(f.DepthValue() > last && f.DepthValue() - last <= 0.4f * Ease(25) + 1e-5f);
        last = f.DepthValue();
    }
    CHECK(Near(last, 0.6f, 0.01f) && f.Following());
    // A blink: it goes on to where it was going.
    for (int i = 0; i < 10; i++) {
        f.Step(Mode::Depth, true, false, kDt, 25, none, &rest);
    }
    CHECK(f.Following() && f.DepthValue() > last);
    // Lost: back to the middle's, then the shift map's own again.
    last = f.DepthValue();
    int steps = 0;
    while (!f.AtRest() && steps++ < 600) {
        f.Step(Mode::Depth, true, false, kDt, 25, none, &rest);
        CHECK(f.AtRest() || std::abs(f.DepthValue() - last) <= 0.45f * Ease(25));
        last = f.AtRest() ? last : f.DepthValue();
    }
    CHECK(f.AtRest() && !f.Following() && Near(last, 0.4f, 0.01f) && steps > 60);
    // The sky: it lets go after kEmptyProbes.
    f.Step(Mode::Depth, true, true, kDt, 100, none, &near);
    Probe sky{true, true, false, false, 0.0f, 0.4f};
    for (int i = 0; i < 200; i++) {
        f.Step(Mode::Depth, true, true, kDt, 100, none, &sky);
    }
    CHECK(f.AtRest());
    f.Step(Mode::Depth, true, true, kDt, 25, none, &near);
    f.Step(Mode::None, true, true, kDt, 25, none, nullptr);
    CHECK(f.AtRest());
}

/// The HUD at `apart`, which no convergence moves: the 3D comes back to rest and stays there.
void Hud(Geometry::Kind kind, float apart, int speed) {
    Follower f;
    FlatThing flat;
    const Geometry g{kind, 0.0f, 0.02f, 100.0f};
    std::array<float, 3> had{};
    float most = 0.0f;
    int away = 0;
    for (int i = 0; i < 1200; i++) {
        const float u = 0.3f + 0.1f * static_cast<float>(i / 60 % 4); // reading along it
        Probe p{false, true, true, false, ZeroAt(g, had[2], apart), 0.0f};
        p.flat = flat.Check(g, had[2], apart, u, 0.9f);
        p.found = !p.flat;
        f.Step(Mode::Geometry, true, true, kDt, speed, g, &p);
        const float now = f.GeometryValue().value_or(0.0f);
        most = std::max(most, std::abs(now));
        away += i >= 600 && now != 0.0f;
        had = {now, had[0], had[1]};
    }
    CHECK(most < (speed <= 25 ? 20.0f : 100.0f));
    CHECK(away == 0);
    // Then a thing of the 3D: followed again.
    for (int i = 0; i < 300; i++) {
        const float shown = ApartAt(g, 0.0f, -0.004f, had[2]);
        Probe p{false, true, true, false, ZeroAt(g, had[2], shown), 0.0f};
        p.flat = flat.Check(g, had[2], shown, 0.5f, 0.5f);
        p.found = !p.flat;
        f.Step(Mode::Geometry, true, true, kDt, speed, g, &p);
        had = {f.GeometryValue().value_or(0.0f), had[0], had[1]};
    }
    CHECK(Near(ApartAt(g, 0.0f, -0.004f, had[2]), 0.0f, 3e-4f));
}

/// A PS1-like core: a thing `apart` between the eyes at convergence 0, two pictures behind.
void GeometryFollow(int speed, float rest) {
    Follower f;
    const Geometry g{Geometry::Kind::Offset, rest, 0.022f, 60.0f};
    std::array<float, 3> had{rest, rest, rest};
    const float thing = -0.012f; // in front of the screen: +40 brings it there
    float last = rest;
    int half = -1;
    for (int i = 1 - kAgreeing; i < 900; i++) { // the first probes only agree
        const float shown = thing + had[2] / 100.0f * 0.03f;
        const Probe p{false, true, true, false, ZeroAt(g, had[2], shown), 0.0f};
        f.Step(Mode::Geometry, true, true, kDt, speed, g, &p);
        const float now = f.GeometryValue().value_or(rest);
        CHECK(std::abs(now - last) <= 40.0f * Ease(speed) + 1e-3f);
        last = now;
        if (half < 0 && now >= rest + 20.0f) {
            half = i + 1;
        }
        had = {now, had[0], had[1]};
    }
    // The player's Convergence stays on top, held at the comfort limit.
    CHECK(Near(last, std::min(40.0f + rest, 60.0f), 0.2f));
    if (rest == 0.0f) {
        CHECK(Near(static_cast<float>(half), std::log(0.5f) / std::log(1.0f - Ease(speed)), 2.0f));
    }
    // A wrong match or two, and nothing there: no matter.
    for (int i = 0; i < 12; i++) {
        const Probe wrong{false, true, i % 4 < 2, false, i < 6 ? 200.0f : -90.0f, 0.0f};
        f.Step(Mode::Geometry, true, true, kDt, speed, g, &wrong);
        CHECK(Near(f.GeometryValue().value_or(rest), last, 0.2f));
    }
    int steps = 0;
    while (f.GeometryValue() && steps++ < 2000) {
        f.Step(Mode::Geometry, false, true, kDt, speed, g, nullptr); // the row off
    }
    CHECK(f.AtRest());
}

} // namespace

int main() {
    Maths();
    Zero();
    Match();
    DepthFollow();
    GeometryFollow(25, 0.0f);
    GeometryFollow(100, 0.0f);
    GeometryFollow(5, 0.0f);
    GeometryFollow(50, 30.0f);
    for (const auto kind : {Geometry::Kind::Offset, Geometry::Kind::Depth}) {
        for (const int speed : {25, 100}) {
            Hud(kind, -0.005f, speed);
            Hud(kind, 0.006f, speed);
        }
    }
    std::printf("%s\n", g_failed ? "FAILED" : "all passed");
    return g_failed ? 1 : 0;
}
