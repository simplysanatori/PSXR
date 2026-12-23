// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: a test aid. The desktop's GPU is too fast to show what a standalone headset's does, so
// PSXR_GPU_TEST_LOAD=GAME,LAYERS,DRAW,SCREEN (ms) stands in for a slow one: one queue, as the
// Frame has, on which a game picture takes GAME, a layer pass LAYERS at 1280x896, the Diorama's draw
// DRAW at 3456x2160 and the screen's pass SCREEN at 2560x1792, scaled by their pixels. A submit joins the
// end of the queue; its fence counts as signalled only once its time on it is over as well. Off:
// Queue gives 0 and nothing changes.

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace PSXR::VR::TestGpu {

enum class Work { Game, Layers, Draw, Screen };

struct Costs {
    double ms[4] = {};
    bool on = false;
};

inline const Costs& Read() {
    static const Costs costs = [] {
        Costs c;
        if (const char* e = std::getenv("PSXR_GPU_TEST_LOAD")) {
            c.on = std::sscanf(e, "%lf,%lf,%lf,%lf", &c.ms[0], &c.ms[1], &c.ms[2], &c.ms[3]) == 4;
        }
        return c;
    }();
    return costs;
}

inline int64_t NowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/// Work joins the queue: when it will be done (steady clock, ns; 0: no test load).
inline int64_t Queue(Work work, uint64_t pixels = 0) {
    const Costs& c = Read();
    if (!c.on) {
        return 0;
    }
    static constexpr double kPixels[4] = {0.0, 1280.0 * 896.0, 3456.0 * 2160.0, 2560.0 * 1792.0};
    const auto i = static_cast<std::size_t>(work);
    const double share = kPixels[i] > 0.0 ? static_cast<double>(pixels) / kPixels[i] : 1.0;
    static std::mutex mutex;
    static int64_t busy_until = 0;
    std::scoped_lock lock{mutex};
    busy_until = std::max(busy_until, NowNs()) + static_cast<int64_t>(c.ms[i] * share * 1e6);
    return busy_until;
}

/// A game picture joins the queue, and the game waits as a core does: for the picture two before.
inline void GamePicture() {
    if (!Read().on) {
        return;
    }
    static int64_t before[2] = {};
    const int64_t done = Queue(Work::Game);
    const int64_t left = before[0] - NowNs();
    before[0] = before[1];
    before[1] = done;
    if (left > 0) {
        std::this_thread::sleep_for(std::chrono::nanoseconds(left));
    }
}

inline bool Done(int64_t done_ns) {
    return done_ns == 0 || NowNs() >= done_ns;
}

inline void Wait(int64_t done_ns) {
    if (done_ns != 0) {
        const int64_t left = done_ns - NowNs();
        if (left > 0) {
            std::this_thread::sleep_for(std::chrono::nanoseconds(left));
        }
    }
}

} // namespace PSXR::VR::TestGpu
