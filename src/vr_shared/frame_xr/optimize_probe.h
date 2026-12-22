// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// Optimize (the Graphics tab's button; the owner, 2026-12-08: the fixed presets did not fit any
// game, it has to measure like Dynamic Resolution does). A press closes the menu and watches
// kSeconds seconds of play (the same per-second figures Dynamic Resolution gets, app.cpp), the GPU
// timer on for them, then sets Internal Resolution and Dynamic Resolution from what it saw:
//   - the factor: the highest one whose game frame's GPU work plus one XR pass fits kLoadShare of
//     the display period, and the second's whole GPU time kBusyShare of it. A game frame's time at
//     another factor is GpuAt's guess: kFixedShare of it does not scale with the pixels (report
//     106: 5-6 ms at 3x, 8-11 at 4x and 5x; the pixels alone say 9 and 15), and it never goes more
//     than one step over the factor it measured, nor up while the refreshes already show repeats;
//   - not measured (no timestamps on the queue): one step down on repeats or late releases, else
//     the factor as it is;
//   - Internal Resolution is set so that its ceiling (two steps more in the immersive modes,
//     VideoCore::Immersive::AdjustResolution) is that factor, and Dynamic Resolution comes on: it
//     starts there and steps down when a scene needs it. Where no setting has that ceiling (2x in
//     an immersive mode), the factor is the game's remembered level instead.
// Nothing else changes (foveation, upscaling and Frame Generation stay as they are).

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace FrameXr::Optimize {

inline constexpr int kSeconds = 10;       ///< judged seconds it measures
inline constexpr int kSettleSeconds = 2;  ///< left out after the press, a pause or a new factor
inline constexpr int kGiveUpSeconds = 40; ///< seconds of any kind before it stops
inline constexpr double kLoadShare = 0.8;
inline constexpr double kBusyShare = 0.85;
inline constexpr double kFixedShare = 0.3;
inline constexpr double kUpRepeatShare = 0.02;
inline constexpr double kDownRepeatShare = 0.05;
inline constexpr double kLatePerSecond = 1.0;
inline constexpr int kMaxFactor = 8;

/// One second of play, as app.cpp gives Dynamic Resolution (DynamicResolution::Second).
struct Sample {
    double seconds = 1.0;
    uint32_t display_frames = 0;
    double period_ms = 0.0;
    uint32_t emu_frames = 0;
    double emu_gpu_ms = 0.0; ///< a game frame's GPU time (0: not measured)
    double xr_pass_ms = 0.0; ///< one XR pass's GPU time (0: none or not measured)
    uint32_t xr_draws = 0;
    uint32_t xr_repeats = 0;
    uint32_t late_releases = 0;
    int factor = 0; ///< the factor drawn (0: not known)
    bool live = true;
};

constexpr bool Judged(const Sample& s) {
    return s.live && s.emu_frames > 0 && s.period_ms > 0.0 && s.factor > 0 && s.seconds > 0.0;
}

/// A game frame's GPU time `gpu_ms` at factor `from`, guessed at factor `to`.
constexpr double GpuAt(double gpu_ms, int from, int to) {
    if (from <= 0 || to <= 0) {
        return gpu_ms;
    }
    const double r = static_cast<double>(to) / static_cast<double>(from);
    return gpu_ms * (kFixedShare + (1.0 - kFixedShare) * r * r);
}

/// The factor drawn with Internal Resolution `setting` and `steps` more for the immersive modes
/// (VideoCore::Immersive::AdjustResolution).
constexpr int CeilingOf(int setting, int steps, int max = kMaxFactor) {
    if (steps <= 0) {
        return setting;
    }
    const int capped = setting > max ? setting : max;
    return setting + steps < capped ? setting + steps : capped;
}

/// The lowest Internal Resolution whose ceiling is `factor` (the most room for Dynamic
/// Resolution under it); else the highest under it, at least 1.
constexpr int SettingFor(int factor, int steps, int max = kMaxFactor) {
    if (factor > max) {
        return factor; // a host whose Internal Resolution goes higher: no steps are added there
    }
    for (int s = 1; s <= max; ++s) {
        if (CeilingOf(s, steps, max) == factor) {
            return s;
        }
    }
    int best = 1;
    for (int s = 1; s <= max; ++s) {
        if (CeilingOf(s, steps, max) <= factor) {
            best = s;
        }
    }
    return best;
}

struct Plan {
    int factor = 0;    ///< the factor to draw at (Dynamic Resolution's ceiling)
    int setting = 0;   ///< Internal Resolution
    bool seed = false; ///< the setting's ceiling is not `factor`: the game's remembered level
    bool measured = false;
    int from = 0; ///< the factor it measured at
    double gpu_ms = 0.0;
    double pass_ms = 0.0;
    double period_ms = 0.0;
    double load_ms = 0.0; ///< at `factor`
    double fps = 0.0;
    double repeat_share = 0.0;
    double late_per_s = 0.0;
};

/// `seconds`: the judged ones, oldest first (at least one); `steps`: the immersive modes' extra
/// steps now; `most`: the highest factor worth drawing (the top screen's image is not made smaller
/// up to it: XrLayerLimit::MostTopScale; a host's own maximum, which can be over kMaxFactor).
Plan Decide(const std::vector<Sample>& seconds, int steps, int most = kMaxFactor);

/// The seconds it takes.
class Probe {
public:
    enum class Step { Idle, Measuring, Done, Stopped };
    void Start(uint64_t title);
    void Cancel();
    Step Note(const Sample& s, uint64_t title);
    bool Running() const {
        return running;
    }
    int Percent() const {
        return static_cast<int>(samples.size()) * 100 / kSeconds;
    }
    const std::vector<Sample>& Seconds() const {
        return samples;
    }

private:
    bool running = false;
    uint64_t title = 0;
    int settle = 0;
    int total = 0;
    int last_factor = 0; ///< the last judged second's
    std::vector<Sample> samples;
};

/// The toast once applied (draft wording).
std::string ResultToast(const Plan& plan, bool dynamic);
std::string ProgressToast(int percent);
inline constexpr const char* kStoppedToast = "Optimize: Stopped"; // draft

// The running app (optimize_probe.cpp).
/// Any thread (the menu's button): starts at the next second.
void Ask();
/// XR thread, each second (app.cpp): the second, the running game's title ID, the immersive
/// modes' extra steps now and the highest factor worth drawing (Decide). Shows the progress and
/// logs the result.
void NoteSecond(const Sample& s, uint64_t title, int steps, int most);
/// Any thread: stops (VR ended).
void Cancel();
/// Any thread: a run is asked for or under way (the GPU timer runs for it).
bool Running();
/// XR thread (VrUi): the result to apply, once.
std::optional<Plan> TakePlan();

} // namespace FrameXr::Optimize
