// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen: placing generated frames at the headset's refreshes (extends Azahar VR's Frame
// Generation; the even cases never come here). FrameGenPlacer is PSXR's (6a0404748); Azahar VR
// took it back as frame_gen_place.h (596945f91) and added FrameGenPlacement (the switch on a
// 30-frame window, the show refresh by time), ported here from there.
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

/// Placed frames between two game frames, at most (LSFG_MAX_GENERATIONS; the pacer stops at 3).
inline constexpr int kFramePlacedMaxGenerations = 5;

/// The choice between the pacer's placement and placed frames, one for both eyes. A score over
/// about a second of game frames switches between the two (the arrival times are seen at
/// refreshes, so the measured rate wobbles): a hitch never takes an even game off the pacer's
/// placement, and a little tolerance keeps a game near 30 or 60 even.
///
/// The game's rate is the average over the last kWindow game frames, not the pacer's quick one:
/// a game whose frames land right on a refresh boundary is seen one refresh early or late, and
/// the quick average then wobbles enough to call an even 60 -> 120 uneven.
struct FrameGenPlacement {
    static constexpr int kWindow = 30;
    static constexpr int64_t kMaxGapNs = 100'000'000; ///< longer: a stall, the window starts again

    FrameGenPlacer placer{};
    int64_t window[kWindow + 1] = {};
    int window_n = 0;   ///< arrival times held (up to kWindow + 1)
    int window_head = 0; ///< where the next goes
    bool placed = false;
    int ngen = 0;    ///< placed: the frames made for the last game frame
    float alpha[kFramePlacedMaxGenerations] = {};
    uint64_t arrivals = 0;
    int show_k = 1;  ///< placed: a new frame every show_k refreshes (60 at 120 Hz: 2)
    int score = 0;   ///< -30..30: game frames the cadence looked uneven, less even
    int last_pick = 0;
    int64_t anchor_ns = 0; ///< the last game frame taken (a show refresh)
    uint32_t last_mode = 0;

    void Reset() {
        *this = FrameGenPlacement{};
    }

    static double HalfRefreshNs(float display_hz) {
        return display_hz > 1.0f ? 0.5e9 / static_cast<double>(display_hz) : 0.0;
    }

    /// Whether this refresh may take a new game frame: placed frames at a rate k refreshes apart
    /// (60 at 120 Hz) show on every k-th refresh from the last game frame taken.
    bool ShowRefresh(int64_t now_ns, float display_hz) const {
        if (!placed || show_k <= 1 || anchor_ns == 0 || display_hz <= 1.0f) {
            return true;
        }
        const double refresh_ns = 1e9 / static_cast<double>(display_hz);
        const long k = std::lround(static_cast<double>(now_ns - anchor_ns) / refresh_ns);
        return k % show_k == 0;
    }

    /// The average game frame interval over the window; `fallback` until it holds 8 frames.
    double WindowInterval(double fallback) const {
        if (window_n < 9) {
            return fallback;
        }
        const int newest = (window_head + kWindow) % (kWindow + 1);
        const int oldest = window_n <= kWindow ? 0 : window_head;
        return static_cast<double>(window[newest] - window[oldest]) / (window_n - 1);
    }

    void NoteArrival(int64_t now_ns) {
        if (window_n > 0) {
            const int64_t last = window[(window_head + kWindow) % (kWindow + 1)];
            if (now_ns - last > kMaxGapNs || now_ns <= last) {
                window_n = 0;
                window_head = 0;
            }
        }
        window[window_head] = now_ns;
        window_head = (window_head + 1) % (kWindow + 1);
        window_n = std::min(window_n + 1, kWindow + 1);
    }

    /// A game frame was taken at `now_ns`; `pacer_interval_ns` (the pacer's quick average) is
    /// used until the window fills. Returns true when it switched between the pacer's placement
    /// and placed frames.
    bool OnGameFrame(int64_t now_ns, uint32_t mode, double pacer_interval_ns, float display_hz,
                     int max = kFramePlacedMaxGenerations) {
        if (mode != last_mode) {
            Reset();
            last_mode = mode;
        }
        arrivals++;
        anchor_ns = now_ns;
        NoteArrival(now_ns);
        const double interval_ns = WindowInterval(pacer_interval_ns);
        const double fps = 1e9 / std::max(1.0e6, interval_ns);
        const double out_hz = OutputHz(mode, fps, display_hz);
        const bool uneven = !EvenCadence(fps, out_hz, display_hz, 0.12);
        score = std::clamp(score + (uneven ? 1 : -1), -30, 30);
        bool switched = false;
        if ((!placed && score >= 20) || (placed && score <= -20)) {
            placed = !placed;
            switched = true;
        }
        if (!placed || display_hz <= 1.0f) {
            placer.Reset();
            ngen = 0;
            show_k = 1;
            return switched;
        }
        // Every k-th refresh shows a new frame (60 at 120 Hz: every other). A rate that is no
        // whole number of refreshes (90 at 120 Hz) gets one a refresh: up to the target is up to
        // the headset's rate there.
        const double per = static_cast<double>(display_hz) / out_hz;
        show_k = std::max(1, static_cast<int>(std::lround(per)));
        if (std::fabs(per - show_k) >= 0.05) {
            show_k = 1;
        }
        const double refresh_ns = 1e9 / static_cast<double>(display_hz);
        ngen = placer.OnArrival(now_ns, arrivals, interval_ns, show_k * refresh_ns,
                                0.5 * refresh_ns, alpha,
                                std::clamp(max, 0, kFramePlacedMaxGenerations));
        return switched;
    }

    /// Placed: the slot this refresh shows, 0..ngen (ngen: the real frame). `have_pair`: two
    /// game frames are in (the generated ones are made). A refresh between two show refreshes
    /// keeps the last one.
    int Pick(int64_t now_ns, float display_hz, bool show_refresh, bool have_pair) {
        const double half = HalfRefreshNs(display_hz);
        const double a = placer.AlphaNow(now_ns, arrivals, half);
        const double margin = half / placer.interval_ns;
        int pick = ngen; // the real frame
        if (a < 0.999 && ngen > 0 && have_pair) {
            pick = 0;
            for (int g = 0; g < ngen; g++) {
                if (alpha[g] <= a + margin) {
                    pick = g;
                }
            }
        }
        if (!show_refresh) {
            pick = std::min(last_pick, ngen);
        }
        last_pick = pick;
        return pick;
    }
};

} // namespace PSXR::VR::FrameGen
