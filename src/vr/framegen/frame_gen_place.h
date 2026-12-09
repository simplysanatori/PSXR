// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen: placing generated frames at the headset's refreshes (extends Azahar VR's Frame
// Generation; nothing here is Azahar's, and the even cases never come here).
//
// Azahar's pacer makes n frames at the fixed times 1/(n+1), 2/(n+1)... of the game's frame
// interval. When the output rate divides evenly into the game's (2x, 30 -> 90 or 120, 60 -> 120)
// those land on refreshes and every refresh shows the next one. When it doesn't (PAL 50 -> 120 is
// 2.4 refreshes a game frame, 50 -> 90 is 1.8) they don't: some are never on view, some twice,
// and what is shown moves unevenly (the judder Frame Generation was meant to take away).
//
// Here the shown content follows a clock of its own, in game frames, that runs at the game's rate
// (the pacer's smoothed interval) and is steered a little at each game frame towards a fixed lag
// behind the newest one. At a game frame's arrival the refreshes until the next one are known, so
// the frames are made for exactly the content times those refreshes will show (LSFG takes any
// time: lsfg_chain_set_timestamp). Each refresh then shows the frame made for it.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace PSXR::VR::FrameGen {

/// Whether Azahar's own placement is even: the headset's refreshes per output and the outputs
/// per game frame are both whole numbers (within `tolerance`). `out_hz`: Azahar's output rate
/// (the game's rate times 2 or 3, or the target, each capped at the display's).
constexpr bool EvenCadence(double game_fps, double out_hz, double display_hz,
                           double tolerance = 0.15) {
    if (game_fps <= 1.0 || out_hz <= 1.0 || display_hz <= 1.0) {
        return true;
    }
    const auto off = [](double x) {
        const double r = x - static_cast<double>(static_cast<int64_t>(x + 0.5));
        return r < 0 ? -r : r;
    };
    return off(display_hz / out_hz) <= tolerance && off(out_hz / game_fps) <= tolerance;
}

/// Azahar's output rate for a mode (FrameGenPacer::OnGameFrame's arithmetic): the game's rate
/// times 2 or 3, or the target 60 / 90 / 120, capped at the display's rate (when known).
inline double OutputHz(uint32_t mode, double game_fps, double display_hz) {
    double out = mode == 1   ? game_fps * 2.0
                 : mode == 2 ? game_fps * 3.0
                 : mode == 3 ? 60.0
                 : mode == 4 ? 90.0
                 : mode == 5 ? 120.0
                             : game_fps;
    return display_hz >= 40.0 ? std::min(out, display_hz) : out;
}

struct FrameGenPlacer {
    double u = 0.0;          ///< the content shown now, in game frames (frame n is at u = n)
    int64_t u_time = 0;      ///< when `u` was
    double interval_ns = 33'333'333.0;
    bool valid = false;

    void Reset() {
        valid = false;
        u_time = 0;
    }

    void Advance(int64_t now_ns) {
        if (valid && u_time != 0) {
            u += static_cast<double>(now_ns - u_time) / interval_ns;
        }
        u_time = now_ns;
    }

    /// Game frame `n` arrived (frames n-1 and n are the pair to make frames between), with the
    /// pacer's smoothed interval. Fills `alphas` (ascending, in 0..1) with the content times the
    /// show refreshes at now + half + j * show_period (j = 0, 1, ...; now is a show refresh)
    /// will want while they are between n-1 and n, at most `max`; returns how many.
    int OnArrival(int64_t now_ns, uint64_t n, double interval, double show_period_ns,
                  double half_refresh_ns, float* alphas, int max) {
        // The arrivals are seen at refreshes (a game frame at 50 fps looks 16.7 or 25 ms long at
        // 120 Hz), so the clock's rate is a slow average of the pacer's interval and its steering
        // gentle: the content steps stay even and the clock still follows the game.
        Advance(now_ns);
        interval_ns = valid ? 0.95 * interval_ns + 0.05 * std::max(1.0e6, interval)
                            : std::max(1.0e6, interval);
        // The lag behind the newest frame: about one frame, set so the refreshes' content times
        // fall half a show period apart from the pair's ends (n-1 + 0.5 step, 1.5 steps, ...),
        // never on a boundary where timing noise would pick the frame before or after.
        const double lag = 1.0 + (half_refresh_ns - 0.5 * show_period_ns) / interval_ns;
        const double want = static_cast<double>(n) - lag;
        if (!valid || std::fabs(want - u) > 1.5) {
            u = want; // first frame, or a stall or a jump: start again here
            valid = true;
        } else {
            u += 0.03 * (want - u); // steered gently: no visible step
        }
        int count = 0;
        for (int j = 0; j < 64 && count < max; j++) {
            const double uj = u + (half_refresh_ns + j * show_period_ns) / interval_ns;
            const double a = uj - static_cast<double>(n - 1);
            if (a < 0.0) {
                continue; // behind the pair (the steering catches up)
            }
            if (a >= 0.999) {
                break; // from here on the real frame n (or the next pair)
            }
            alphas[count++] = static_cast<float>(a);
        }
        return count;
    }

    /// The content time this refresh wants, relative to frame n-1 (0..1 between n-1 and n; 1 or
    /// more: frame n itself).
    double AlphaNow(int64_t now_ns, uint64_t n, double half_refresh_ns) {
        Advance(now_ns);
        return u + half_refresh_ns / interval_ns - static_cast<double>(n - 1);
    }
};

} // namespace PSXR::VR::FrameGen
