// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-rows: the game's numbers for the Stats tab (Azahar VR's EmuStats: App FPS, Speed,
// Frame Time, Peak Frame Time, Slow Frames), over whole seconds. Azahar's rules
// (src/core/perf_stats.cpp): a frame's time is the wall time from the frame before to it, and a
// frame over 125% of the game's frame time is slow.

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>

namespace PSXR::VR {

struct GameSecond {
    double fps = 0.0;           ///< the game's own pictures a second
    double speed = 0.0;         ///< 1.0: full speed
    double frame_ms = 0.0;      ///< the mean frame time
    double frame_peak_ms = 0.0; ///< the longest
    uint32_t slow_frames = 0;   ///< over 125% of the game's frame time
    bool valid = false;         ///< a whole second measured
};

class GameSecondMeter {
public:
    using Clock = std::chrono::steady_clock;

    /// The core's thread, once a frame: `picture` a new picture (not the one before again),
    /// `rate` the game's frames a second at full speed.
    void Frame(bool picture, double rate, Clock::time_point now = Clock::now()) {
        if (have_last && now - last > std::chrono::milliseconds(500)) {
            Pause(); // a pause, a load or a hitch this long: the time away is no frame's
        }
        if (!have_last) {
            have_last = true;
            window_start = now;
        } else {
            const double dt = std::chrono::duration<double>(now - last).count();
            sum += dt;
            peak = std::max(peak, dt);
            timed++;
            if (rate > 1.0 && dt > 1.25 / rate) {
                slow++;
            }
        }
        last = now;
        frames++;
        pictures += picture ? 1 : 0;
        const double w = std::chrono::duration<double>(now - window_start).count();
        if (w < 1.0) {
            return;
        }
        GameSecond g;
        g.fps = pictures / w;
        g.speed = rate > 1.0 ? frames / w / rate : 0.0;
        g.frame_ms = timed ? sum / timed * 1000.0 : 0.0;
        g.frame_peak_ms = peak * 1000.0;
        g.slow_frames = slow;
        g.valid = true;
        {
            std::scoped_lock lock{mutex};
            last_second = g;
        }
        window_start = now;
        frames = pictures = timed = slow = 0;
        sum = peak = 0.0;
    }

    /// Paused or stopped: the time away is no frame's.
    void Pause() {
        have_last = false;
        frames = pictures = timed = slow = 0;
        sum = peak = 0.0;
    }

    /// Any thread.
    GameSecond Last() const {
        std::scoped_lock lock{mutex};
        return last_second;
    }

    /// With the game gone: no numbers.
    void Clear() {
        Pause();
        std::scoped_lock lock{mutex};
        last_second = {};
    }

private:
    bool have_last = false;
    Clock::time_point last{}, window_start{};
    uint32_t frames = 0, pictures = 0, timed = 0, slow = 0;
    double sum = 0.0, peak = 0.0;
    mutable std::mutex mutex;
    GameSecond last_second{};
};

} // namespace PSXR::VR
