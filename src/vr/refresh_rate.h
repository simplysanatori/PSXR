// Copyright 2026 Azahar VR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR display: Azahar VR's src/frame_xr/refresh_rate.h (release/v1.6.0-rc3 c00087c07), as is
// but for the namespace. The setting is VR/refresh_rate (settings_keys.h kRefreshRate): 0 Off,
// 1 Auto, else Hz.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

// AzaharVR: display refresh rates a headset's player can choose (vr_refresh_rate),
// supporting Off (leave system rate untouched), Auto (match game FPS), and fixed Hz.
namespace PSXR::VR::RefreshRate {

inline constexpr std::array<int, 4> kHz{72, 90, 120, 144};
inline constexpr int kOffSetting = 0;  ///< Leave system refresh rate untouched
inline constexpr int kAutoSetting = 1; ///< Auto-match game FPS (120 Hz for 60 FPS, 90/120 for 30)

/// Bit i: the headset offers kHz[i].
template <class Rates>
unsigned Mask(const Rates& offered) {
    unsigned mask = 0;
    for (const float hz : offered) {
        for (std::size_t i = 0; i < kHz.size(); i++) {
            if (hz > static_cast<float>(kHz[i]) - 1.0f && hz < static_cast<float>(kHz[i]) + 1.0f) {
                mask |= 1u << i;
            }
        }
    }
    return mask;
}

/// A choice to make: two rates or more.
constexpr bool Shown(unsigned mask) {
    return (mask & (mask - 1)) != 0;
}

/// The setting value of menu choice `index`: 0 = Off, 1 = Auto, 2+ = offered fixed Hz (lowest first).
constexpr int HzOf(unsigned mask, int index) {
    if (mask == 0) {
        return 0;
    }
    if (index <= 0) {
        return kOffSetting;
    }
    if (index == 1) {
        return kAutoSetting;
    }
    int rem = index - 2;
    int hz = 0;
    for (std::size_t i = 0; i < kHz.size(); i++) {
        if ((mask & (1u << i)) != 0) {
            hz = kHz[i];
            if (rem-- <= 0) {
                return hz;
            }
        }
    }
    return hz;
}

/// The menu choice index for `setting_hz`: 0 = Off, 1 = Auto, else 2 + highest offered up to it.
constexpr int IndexOf(unsigned mask, int setting_hz) {
    if (setting_hz == kOffSetting) {
        return 0;
    }
    if (setting_hz == kAutoSetting) {
        return 1;
    }
    int index = 2;
    int at = 2;
    for (std::size_t i = 0; i < kHz.size(); i++) {
        if ((mask & (1u << i)) != 0) {
            if (kHz[i] <= setting_hz) {
                index = at;
            }
            at++;
        }
    }
    return index;
}

/// The fixed rate (or kOffSetting / kAutoSetting) to apply for `setting_hz`; 0 if none offered.
constexpr int Wanted(unsigned mask, int setting_hz) {
    if (mask == 0) {
        return 0;
    }
    if (setting_hz == kOffSetting) {
        return kOffSetting;
    }
    if (setting_hz == kAutoSetting) {
        return kAutoSetting;
    }
    return HzOf(mask, IndexOf(mask, setting_hz));
}

/// Pure helper: chooses the ideal offered display Hz for Auto mode given live game FPS and
/// whether Motion Clarity (Black Frame Insertion) is active.
constexpr int AutoTargetHz(unsigned mask, float game_fps, bool motion_clarity_on) {
    if (mask == 0) {
        return 0;
    }
    const auto has = [mask](int target) constexpr {
        for (std::size_t i = 0; i < kHz.size(); i++) {
            if (kHz[i] == target && (mask & (1u << i)) != 0) {
                return true;
            }
        }
        return false;
    };
    int highest = 0;
    int lowest = 0;
    for (std::size_t i = 0; i < kHz.size(); i++) {
        if ((mask & (1u << i)) != 0) {
            if (lowest == 0) {
                lowest = kHz[i];
            }
            highest = kHz[i];
        }
    }
    if (motion_clarity_on) {
        return has(120) ? 120 : (has(144) ? 144 : highest);
    }
    if (game_fps >= 45.0f) {
        // 60 FPS games: 120 Hz gives exact 2:1 frame pacing (144 Hz is 2.4x and judders).
        return has(120) ? 120 : (has(90) ? 90 : highest);
    }
    if (game_fps > 5.0f) {
        // 30 FPS games: 90 Hz gives exact 3:1 pacing with lower GPU/battery load, else 120 Hz (4:1).
        return has(90) ? 90 : (has(120) ? 120 : highest);
    }
    // Menu / idle: comfortable 90 Hz default if offered.
    return has(90) ? 90 : (has(120) ? 120 : lowest);
}

/// Stateful hysteresis filter for Auto Refresh-Rate Matching: measures live game FPS in 1-second
/// windows and requires 3 seconds of steady target agreement before switching display modes.
class AutoSelector {
public:
    static constexpr double kWindowSec = 1.0;
    static constexpr double kHysteresisSec = 3.0;

    int Update(unsigned mask, std::uint64_t game_swaps, bool game_live, bool motion_clarity_on,
               double dt_sec) {
        if (mask == 0) {
            return 0;
        }
        const double dt = std::isfinite(dt_sec) ? std::clamp(dt_sec, 0.0, 0.5) : 0.0;
        if (!game_live) {
            has_baseline_ = false;
            window_sec_ = 0.0;
            measured_fps_ = 0.0f;
            const int target = AutoTargetHz(mask, 0.0f, motion_clarity_on);
            if (current_hz_ == 0) {
                current_hz_ = target;
            }
            return current_hz_;
        }
        if (!has_baseline_) {
            last_swaps_ = game_swaps;
            has_baseline_ = true;
            window_sec_ = 0.0;
        } else {
            window_sec_ += dt;
            if (window_sec_ >= kWindowSec) {
                const std::uint64_t delta =
                    game_swaps >= last_swaps_ ? (game_swaps - last_swaps_) : 0;
                measured_fps_ = static_cast<float>(static_cast<double>(delta) / window_sec_);
                last_swaps_ = game_swaps;
                window_sec_ = 0.0;
            }
        }
        const int target = AutoTargetHz(mask, measured_fps_, motion_clarity_on);
        if (current_hz_ == 0 || (motion_clarity_on && target != current_hz_)) {
            current_hz_ = target;
            pending_hz_ = target;
            steady_sec_ = 0.0;
            return current_hz_;
        }
        if (target == current_hz_) {
            pending_hz_ = target;
            steady_sec_ = 0.0;
            return current_hz_;
        }
        if (target != pending_hz_) {
            pending_hz_ = target;
            steady_sec_ = 0.0;
        } else {
            steady_sec_ += dt;
            if (steady_sec_ >= kHysteresisSec) {
                current_hz_ = target;
                steady_sec_ = 0.0;
            }
        }
        return current_hz_;
    }

    void Reset() {
        has_baseline_ = false;
        last_swaps_ = 0;
        window_sec_ = 0.0;
        measured_fps_ = 0.0f;
        current_hz_ = 0;
        pending_hz_ = 0;
        steady_sec_ = 0.0;
    }

    float measured_fps() const {
        return measured_fps_;
    }

private:
    bool has_baseline_ = false;
    std::uint64_t last_swaps_ = 0;
    double window_sec_ = 0.0;
    float measured_fps_ = 0.0f;
    int current_hz_ = 0;
    int pending_hz_ = 0;
    double steady_sec_ = 0.0;
};

/// What the running session offers (headsets exposing XR_FB_display_refresh_rate; else 0).
inline std::atomic<unsigned> g_offered{0};

} // namespace PSXR::VR::RefreshRate
