// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include <algorithm>

#include <fmt/format.h>

#include "frame_xr/optimize_probe.h"

namespace FrameXr::Optimize {

namespace {

double Median(std::vector<double> v) {
    if (v.empty()) {
        return 0.0;
    }
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

} // namespace

Plan Decide(const std::vector<Sample>& seconds, int steps, int most) {
    Plan p;
    std::vector<const Sample*> judged;
    for (const Sample& s : seconds) {
        if (Judged(s)) {
            judged.push_back(&s);
        }
    }
    if (judged.empty()) {
        p.factor = p.from = 1;
        p.setting = SettingFor(1, steps);
        p.seed = CeilingOf(p.setting, steps) != p.factor;
        return p;
    }
    p.from = judged.back()->factor;
    std::vector<double> gpu, pass, period, fps, draws, repeats, late;
    for (const Sample* s : judged) {
        if (s->emu_gpu_ms > 0.0) {
            gpu.push_back(GpuAt(s->emu_gpu_ms, s->factor, p.from)); // all at the last factor
        }
        if (s->xr_pass_ms > 0.0) {
            pass.push_back(s->xr_pass_ms);
        }
        period.push_back(s->period_ms);
        fps.push_back(s->emu_frames / s->seconds);
        draws.push_back(s->xr_draws / s->seconds);
        if (s->xr_draws >= 30) {
            repeats.push_back(static_cast<double>(s->xr_repeats) / s->xr_draws);
        }
        late.push_back(s->late_releases / s->seconds);
    }
    p.measured = gpu.size() * 2 >= judged.size() && gpu.size() >= 3;
    p.gpu_ms = Median(gpu);
    p.pass_ms = Median(pass);
    p.period_ms = Median(period);
    p.fps = Median(fps);
    p.repeat_share = Median(repeats);
    p.late_per_s = Median(late);
    const double per_draw_s = Median(draws);
    const bool troubled = p.repeat_share > kDownRepeatShare || p.late_per_s > kLatePerSecond;
    const bool calm = p.repeat_share <= kUpRepeatShare && p.late_per_s <= kLatePerSecond;
    if (p.measured) {
        const int top = std::clamp(calm ? p.from + 1 : p.from, 1, most);
        const double budget = kLoadShare * p.period_ms;
        p.factor = 1;
        for (int f = top; f >= 1; --f) {
            const double game = GpuAt(p.gpu_ms, p.from, f);
            const double load = game + p.pass_ms;
            const double busy = p.fps * game + per_draw_s * p.pass_ms; // ms a second
            if (load <= budget && busy <= kBusyShare * 1000.0) {
                p.factor = f;
                break;
            }
        }
        p.load_ms = GpuAt(p.gpu_ms, p.from, p.factor) + p.pass_ms;
    } else {
        p.factor = std::clamp(troubled ? p.from - 1 : p.from, 1, most);
    }
    p.setting = SettingFor(p.factor, steps);
    p.seed = CeilingOf(p.setting, steps) != p.factor;
    return p;
}

void Probe::Start(uint64_t title_) {
    running = true;
    title = title_;
    settle = kSettleSeconds;
    total = 0;
    last_factor = 0;
    samples.clear();
}

void Probe::Cancel() {
    running = false;
    samples.clear();
}

Probe::Step Probe::Note(const Sample& s, uint64_t title_) {
    if (!running) {
        return Step::Idle;
    }
    if (title_ != title || ++total > kGiveUpSeconds) {
        running = false;
        return Step::Stopped;
    }
    if (!Judged(s)) {
        settle = kSettleSeconds; // paused, the menu, a Load
        return Step::Measuring;
    }
    if (last_factor != 0 && last_factor != s.factor) {
        settle = std::max(settle, kSettleSeconds); // the new factor's own hitch
    }
    last_factor = s.factor;
    if (settle > 0) {
        --settle;
        return Step::Measuring;
    }
    samples.push_back(s);
    if (static_cast<int>(samples.size()) >= kSeconds) {
        running = false;
        return Step::Done;
    }
    return Step::Measuring;
}

std::string ResultToast(const Plan& plan, bool dynamic) { // draft
    return dynamic ? fmt::format("Optimize: Internal Resolution {}x, Dynamic Resolution On",
                                 plan.setting)
                   : fmt::format("Optimize: Internal Resolution {}x", plan.setting);
}

std::string ProgressToast(int percent) { // draft
    return fmt::format("Optimize: Measuring {}%", std::clamp(percent, 0, 100));
}

} // namespace FrameXr::Optimize
