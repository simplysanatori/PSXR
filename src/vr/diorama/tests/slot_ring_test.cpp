// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: SlotRing on a simulated GPU, against the rule before it (the newest set or
// nothing, three slots), with the Frame's numbers of 2026-12-22: Tokimeki Memorial at 200 % Fast
// Forward, a picture's layer pass 8.5 ms, the game 2.9 ms, the Diorama's draw 5 ms, one queue.

#include <algorithm>
#include <cstdio>
#include <vector>

#include "vr/diorama/slot_ring.h"

namespace {

using PSXR::VR::Diorama::SlotRing;

int g_failed = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                   \
            g_failed++;                                                                            \
        }                                                                                          \
    } while (0)

struct Result {
    double longest = 0.0; ///< ms one set stayed on view while newer ones came
    double oldest = 0.0;  ///< ms from a set's submit to the last refresh it is shown at
    int shown = 0, skipped = 0;
    bool backwards = false, torn = false;
};

/// The rule before: LayerIntake::Submit took the slot that is neither on view nor the newest (and
/// waited for it), Acquire showed the newest one once it was finished.
struct Before {
    static constexpr int kSlots = 3;
    double done[kSlots] = {};
    int drawn = -1, latest = -1;
};

struct Load {
    double picture_ms, pass_ms, game_ms, draw_ms;
};

Result Run(const Load& heavy, bool old_rule, double seconds = 10.0) {
    Result r;
    // Half a second of an idle GPU first (the game before Fast Forward): a set is on view.
    constexpr double kCalmMs = 500.0;
    const Load calm{1000.0 / 60.0, 0.3, 1.0, 1.0};
    constexpr double kRefresh = 1000.0 / 120.0;
    double gpu = 0.0; // busy until
    const auto queue = [&](double now, double ms) { return gpu = std::max(gpu, now) + ms; };
    SlotRing ring;
    Before before;
    double done[SlotRing::kSlots] = {};
    std::vector<double> made{0.0}; // by serial
    uint64_t in_slot[SlotRing::kSlots] = {};
    uint64_t serial = 0, on_view = 0;
    double since = 0.0, next_picture = 0.0, draw_done = 0.0;
    int draw_slot = -1;
    for (double now = 0.0; now < seconds * 1000.0; now += kRefresh) {
        while (next_picture <= now) {
            const double t = next_picture;
            const Load& load = t < kCalmMs ? calm : heavy;
            queue(t, load.game_ms);
            double wait = 0.0;
            if (old_rule) {
                int i = 0;
                while (i == before.drawn || i == before.latest) {
                    i++;
                }
                wait = std::max(0.0, before.done[i] - t);
                before.done[i] = queue(t + wait, load.pass_ms);
                before.latest = i;
                in_slot[i] = ++serial;
                made.push_back(t);
            } else {
                ring.Update([&](int i) { return done[i] <= t; });
                const int i = ring.ForWrite([](int) { return false; });
                if (i < 0) {
                    r.skipped++;
                } else {
                    r.torn |= draw_slot == i && draw_done > t; // a draw still reads it
                    ring.Writing(i);
                    done[i] = queue(t, load.pass_ms);
                    ring.Submitted(i, ++serial);
                    in_slot[i] = serial;
                    made.push_back(t);
                }
            }
            // A core waits for the GPU itself: about two pictures ahead of it at most.
            next_picture = std::max(t + wait + load.picture_ms, gpu - 2.0 * load.picture_ms);
        }
        const Load& load = now < kCalmMs ? calm : heavy;
        int show = -1;
        if (old_rule) {
            if (before.latest >= 0 && before.done[before.latest] <= now) {
                before.drawn = before.latest;
            }
            show = before.drawn;
            queue(now, load.draw_ms);
        } else {
            ring.Update([&](int i) { return done[i] <= now; });
            if (draw_slot >= 0 && draw_done <= now) {
                draw_slot = -1;
                ring.Hold(-1);
            }
            show = ring.Take(0);
            if (show >= 0 && draw_slot < 0) {
                draw_slot = show;
                draw_done = queue(now, load.draw_ms);
                ring.Hold(show);
            }
        }
        if (show < 0) {
            continue;
        }
        const uint64_t s = in_slot[show];
        r.backwards |= s < on_view;
        if (s != on_view) {
            on_view = s;
            since = now;
            r.shown++;
        }
        if (now > kCalmMs) {
            r.longest = std::max(r.longest, now + kRefresh - since);
            r.oldest = std::max(r.oldest, now + kRefresh - made[s]);
        }
    }
    return r;
}

} // namespace

int main() {
    struct Case {
        const char* name;
        Load load;
        double most_ms; ///< the longest one set may stay on view
    };
    const Case cases[] = {
        {"60 pictures a second, an idle GPU", {1000.0 / 60.0, 0.3, 1.0, 1.0}, 34.0},
        {"the Frame, Fast Forward 200 %, before its passes got cheaper", {1000.0 / 120.0, 8.5, 2.9, 5.0}, 60.0},
        {"the Frame, normal speed, the same passes", {1000.0 / 60.0, 8.5, 2.9, 5.0}, 60.0},
        {"passes three times as slow", {1000.0 / 120.0, 25.0, 3.0, 5.0}, 160.0},
    };
    for (const Case& c : cases) {
        const Result was = Run(c.load, true), now = Run(c.load, false);
        std::printf("%s:\n  before: %.0f ms on view at the longest, %d sets shown\n"
                    "  now:    %.0f ms on view at the longest, %d sets shown, %d left out, %.0f ms old at most\n",
                    c.name, was.longest, was.shown, now.longest, now.shown, now.skipped, now.oldest);
        CHECK(now.longest <= c.most_ms);
        CHECK(!now.backwards);
        CHECK(!now.torn);
    }
    // The fault: with the Frame's numbers the rule before kept one set for seconds.
    CHECK(Run(cases[1].load, true).longest > 1000.0);
    // After a stop nothing older than its serial comes back.
    SlotRing ring;
    ring.Submitted(0, 1);
    ring.Update([](int) { return true; });
    CHECK(ring.Take(0) == 0);
    CHECK(ring.Take(1) == -1);
    ring.Submitted(1, 2);
    CHECK(ring.Take(1) == -1); // not finished
    ring.Update([](int) { return true; });
    CHECK(ring.Take(1) == 1);
    std::printf("slot_ring_test: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed ? 1 : 0;
}
