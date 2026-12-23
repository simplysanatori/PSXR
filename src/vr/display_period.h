// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: the display's own refresh period. While frames are missed the runtime paces the loop at
// every second, third or fifth refresh and gives that as predictedDisplayPeriod: on the Frame
// 8.33 ms became 16.7 to 41.7 in Dragon Quest VIII (2026-12-22), and Dynamic Resolution, which
// took it for its budget, saw 34 ms of GPU a picture as fine. XR_FB_display_refresh_rate didn't
// help there: it offered 90 Hz alone while the display ran at 120.
//
// So the shortest period seen since the rate last really changed. A change is: a shorter one (a few
// frames in a row), one that is no multiple of it and stays (the system's own switch), or what the
// session says (Reset: a new session, a rate asked for or reported).
//
// For budgets, missed refreshes and what is shown to the player. What flashes or holds pictures by
// the frames the loop makes (Black Frame Insertion, the pacing gate, Frame Generation's in-between
// pictures) follows the runtime's period: with frames missed it must stop.

#pragma once

#include <cmath>
#include <cstdint>

namespace PSXR::VR {

class DisplayPeriod {
public:
    static constexpr int kShorterFrames = 3; ///< a shorter one counts after this many
    static constexpr int kOtherFrames = 60;  ///< one that is no multiple, after this many

    /// Each frame's predictedDisplayPeriod; the display's own.
    int64_t Note(int64_t period_ns) {
        if (period_ns <= 0) {
            return own;
        }
        if (own == 0) {
            own = period_ns;
            return own;
        }
        const double ratio = static_cast<double>(period_ns) / static_cast<double>(own);
        const double whole = std::round(ratio);
        // Its own, or 2, 3.. refreshes a frame (within 3 % of a refresh each).
        if (whole >= 1.0 && std::abs(ratio - whole) < 0.03 * whole) {
            same = 0;
            return own;
        }
        // Another: the same one in a row (within 1 %).
        same = candidate > 0 && std::abs(static_cast<double>(period_ns - candidate)) <
                                    0.01 * static_cast<double>(candidate)
                   ? same + 1
                   : 1;
        candidate = period_ns;
        if (same >= (ratio < 1.0 ? kShorterFrames : kOtherFrames)) {
            own = period_ns;
            same = 0;
        }
        return own;
    }
    /// The rate may be another from here on: the one asked for or reported (0: not known). Where
    /// that isn't what comes, Note finds out.
    void Reset(double hz = 0.0) {
        *this = {};
        own = hz > 1.0 ? static_cast<int64_t>(std::llround(1e9 / hz)) : 0;
    }
    int64_t Ns() const {
        return own;
    }

private:
    int64_t own = 0, candidate = 0;
    int same = 0;
};

} // namespace PSXR::VR
