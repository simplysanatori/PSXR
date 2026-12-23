// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: how long one game picture stays on view while the game makes new ones, each second, for
// the log (a frozen picture under Fast Forward, the owner's Frame test 2026-12-22). A paused game
// makes none, so its time doesn't count.

#pragma once

#include <algorithm>
#include <cstdint>

namespace PSXR::VR {

class OnView {
public:
    /// A refresh of the headset: the picture it shows (`shown`, any id that changes with it; 0: none)
    /// and how many the game has made so far.
    void Note(uint64_t shown, uint64_t made, int64_t now_ns) {
        if (shown == 0) {
            last = 0;
            return;
        }
        if (shown != last) {
            if (last != 0) {
                Took(now_ns);
                pictures++;
            }
            last = shown;
            since_ns = now_ns;
            made_then = made;
        } else if (made == made_then) {
            since_ns = now_ns; // nothing newer to show
        }
        Took(now_ns);
    }
    double TakeMaxMs() {
        const double ms = static_cast<double>(max_ns) / 1e6;
        max_ns = 0;
        return ms;
    }
    uint32_t TakePictures() {
        const uint32_t n = pictures;
        pictures = 0;
        return n;
    }

private:
    void Took(int64_t now_ns) {
        max_ns = std::max(max_ns, now_ns - since_ns);
    }
    uint64_t last = 0, made_then = 0;
    int64_t since_ns = 0, max_ns = 0;
    uint32_t pictures = 0;
};

} // namespace PSXR::VR
