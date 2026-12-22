// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// Optimize in the running app (optimize_probe.h): the probe the menu's button starts, fed by
// app.cpp's seconds; the result is applied by VrUi (MenuPanel::ApplyOptimize).

#include <atomic>
#include <mutex>

#include "common/logging/log.h"
#include "frame_xr/frame_xr.h"
#include "frame_xr/optimize_probe.h"
#include "video_core/vr_dynamic_resolution.h"

namespace FrameXr::Optimize {

namespace {
std::mutex g_mutex;
Probe g_probe;
std::atomic<bool> g_asked{false};
std::optional<Plan> g_plan;

void SetTimer(bool on) {
    VideoCore::DynamicResolution::g_probe.store(on, std::memory_order_relaxed);
}
} // namespace

void Ask() {
    g_asked.store(true);
    SetTimer(true); // the GPU timer from now: the first judged second is measured too
}

bool Running() {
    std::scoped_lock lock{g_mutex};
    return g_asked.load() || g_probe.Running();
}

void Cancel() {
    std::scoped_lock lock{g_mutex};
    g_asked.store(false);
    g_probe.Cancel();
    SetTimer(false);
}

void NoteSecond(const Sample& s, uint64_t title, int steps, int most) {
    std::scoped_lock lock{g_mutex};
    if (g_asked.exchange(false)) {
        if (title == 0) {
            SetTimer(false);
            return; // no game
        }
        g_probe.Start(title);
        g_plan.reset();
        LOG_INFO(Frontend, "optimize: measuring {} seconds of play at {}x", kSeconds, s.factor);
        ShowToastText(ProgressToast(0), ToastTime::Short);
        return; // this second was the menu's
    }
    switch (g_probe.Note(s, title)) {
    case Probe::Step::Idle:
        return;
    case Probe::Step::Measuring:
        ShowToastText(ProgressToast(g_probe.Percent()), ToastTime::Short);
        return;
    case Probe::Step::Stopped:
        SetTimer(false);
        LOG_INFO(Frontend,
                 "optimize: stopped ({} judged seconds, the game changed or not enough "
                 "play)",
                 g_probe.Seconds().size());
        ShowToastText(kStoppedToast, ToastTime::Long);
        return;
    case Probe::Step::Done:
        break;
    }
    SetTimer(false);
    const Plan p = Decide(g_probe.Seconds(), steps, most);
    if (p.measured) {
        LOG_INFO(Frontend,
                 "optimize: at {}x a game frame's GPU time {:.2f} ms, an XR pass {:.2f} ms, {:.1f} "
                 "game frames a second, display period {:.2f} ms, repeats {:.1f} %, late {:.1f} a "
                 "second: {}x ({:.2f} ms of {:.2f}), Internal Resolution {}x{}",
                 p.from, p.gpu_ms, p.pass_ms, p.fps, p.period_ms, 100.0 * p.repeat_share,
                 p.late_per_s, p.factor, p.load_ms, kLoadShare * p.period_ms, p.setting,
                 p.seed ? " (the factor as the game's level)" : "");
    } else {
        LOG_INFO(Frontend,
                 "optimize: at {}x the GPU time was not measured; repeats {:.1f} %, late {:.1f} a "
                 "second, {:.1f} game frames a second: {}x, Internal Resolution {}x{}",
                 p.from, 100.0 * p.repeat_share, p.late_per_s, p.fps, p.factor, p.setting,
                 p.seed ? " (the factor as the game's level)" : "");
    }
    g_plan = p;
}

std::optional<Plan> TakePlan() {
    std::scoped_lock lock{g_mutex};
    std::optional<Plan> out;
    out.swap(g_plan);
    return out;
}

} // namespace FrameXr::Optimize
