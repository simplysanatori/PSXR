// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The menu's grip (PanelGrab, Azahar VR's MoveMenuByGrip) and the beams' idle fade
// (HandActivity, Azahar VR's vis/beam.h).

#include <cmath>
#include <cstdio>

#include "vr/pointer/beam.h"
#include "vr/pointer/panel_grab.h"

using namespace FrameXr::Input;
using FrameXr::Vis::HandActivity;

namespace {
int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                                  \
    do {                                                                                          \
        g_checks++;                                                                               \
        if (!(c)) {                                                                               \
            g_failed++;                                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                              \
        }                                                                                         \
    } while (0)

bool Near(float a, float b, float eps = 1e-3f) {
    return std::abs(a - b) < eps;
}

/// The menu as PSXR opens it: 1.2 m ahead of a head at the origin, 1.05 x 0.70 m.
PanelQuad Menu(const Posef& pose = {{0, 0, 0, 1}, {0, 0, -1.2f}}) {
    return {pose, 1.05f, 0.70f, true, 0.0f};
}

/// The right hand 0.3 m ahead at (x, y), pointing straight ahead, its grip at `grip`.
InputFrame Frame(float x, float y, float z, float grip) {
    InputFrame in;
    in.head_active = true;
    in.head = {{0, 0, 0, 1}, {0, 0, 0}};
    in.hand[1].active = true;
    in.hand[1].aim = {{0, 0, 0, 1}, {x, y, z}};
    in.hand[1].grip = grip;
    in.hand[0].active = true;
    in.hand[0].aim = {{0, 0, 0, 1}, {-0.25f, -0.4f, -0.35f}};
    return in;
}

void Grab() {
    PanelGrab g;
    g.Reset();
    PanelQuad menu = Menu();
    // A grip already down as the menu opens: nothing until it is let go.
    CHECK(!g.Update(Frame(0.0f, 0.0f, -0.3f, 1.0f), menu));
    CHECK(g.Hand() < 0);
    CHECK(!g.Update(Frame(0.0f, 0.0f, -0.3f, 0.0f), menu));
    // Off the menu: nothing.
    CHECK(!g.Update(Frame(0.0f, 0.8f, -0.3f, 1.0f), menu));
    CHECK(g.Hand() < 0);
    CHECK(!g.Update(Frame(0.0f, 0.8f, -0.3f, 0.0f), menu));
    // Under the press threshold: nothing.
    CHECK(!g.Update(Frame(0.1f, 0.1f, -0.3f, 0.5f), menu));
    // Pressed on it: held, and it goes with the hand (here 0.2 m right).
    auto p = g.Update(Frame(0.1f, 0.1f, -0.3f, 0.7f), menu);
    CHECK(g.Hand() == 1);
    CHECK(p && Near(p->position.x, 0.0f) && Near(p->position.z, -1.2f));
    p = g.Update(Frame(0.3f, 0.1f, -0.3f, 0.5f), menu); // above the release threshold: held
    CHECK(p && Near(p->position.x, 0.2f) && Near(p->position.y, 0.0f) &&
          Near(p->position.z, -1.2f));
    // It faces the head: its +Z towards the origin.
    if (p) {
        const Vec3f fwd = Rotate(p->orientation, {0, 0, 1});
        const Vec3f to_head = Normalized(Vec3f{0, 0, 0} - p->position);
        CHECK(Dot(fwd, to_head) > 0.999f);
        menu.pose = *p;
    }
    // Pulled far back: no farther than 3 m; pushed into the head: no nearer than 0.6 m.
    p = g.Update(Frame(0.3f, 0.1f, 0.9f, 1.0f), menu); // its centre 0.2 m from the head
    CHECK(p && Near(Length(p->position), PanelGrab::kNearest));
    p = g.Update(Frame(0.3f, 0.1f, -5.0f, 1.0f), menu);
    CHECK(p && Near(Length(p->position), PanelGrab::kFarthest));
    if (p) {
        menu.pose = *p;
    }
    // Let go: it stays.
    CHECK(!g.Update(Frame(0.0f, 0.0f, -0.3f, 0.3f), menu));
    CHECK(g.Hand() < 0);
    // A hand that loses tracking lets go.
    g.Reset();
    menu = Menu();
    g.Update(Frame(0.0f, 0.0f, -0.3f, 0.0f), menu);
    CHECK(g.Update(Frame(0.0f, 0.0f, -0.3f, 1.0f), menu).has_value());
    InputFrame lost = Frame(0.0f, 0.0f, -0.3f, 1.0f);
    lost.hand[1].active = false;
    CHECK(!g.Update(lost, menu));
    CHECK(g.Hand() < 0);
}

void Fade() {
    HandActivity a;
    HandInput h;
    h.active = true;
    h.aim = {{0, 0, 0, 1}, {0, 0, -0.3f}};
    int64_t t = 1'000'000'000;
    const int64_t step = 8'333'333; // 120 Hz
    for (int i = 0; i < 120; i++, t += step) {
        a.Update(t, h, false);
    }
    CHECK(a.Beam() > 0.99f); // picked up: on
    // Still for longer than kBeamIdleNs: gone.
    for (int64_t end = t + HandActivity::kBeamIdleNs + 1'000'000'000; t < end; t += step) {
        a.Update(t, h, false);
    }
    CHECK(a.Beam() < 0.01f);
    CHECK(!FrameXr::Vis::BeamLevel(a.Beam()).has_value());
    // A button: back.
    for (int i = 0; i < 60; i++, t += step) {
        a.Update(t, h, i == 0);
    }
    CHECK(a.Beam() > 0.99f);
    // Still again, then moved 5 cm: back as well.
    for (int64_t end = t + HandActivity::kBeamIdleNs + 1'000'000'000; t < end; t += step) {
        a.Update(t, h, false);
    }
    CHECK(a.Beam() < 0.01f);
    h.aim.position.x += 0.05f;
    for (int i = 0; i < 60; i++, t += step) {
        a.Update(t, h, false);
    }
    CHECK(a.Beam() > 0.99f);
}
} // namespace

int main() {
    Grab();
    Fade();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
