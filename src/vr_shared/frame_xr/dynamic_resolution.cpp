// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include "common/atomic_file.h" // AzaharFrame fixd
#include "common/file_util.h"
#include "common/logging/log.h"
#include "common/settings.h"
#include "frame_xr/dynamic_resolution.h"
#include "video_core/vr_dynamic_resolution.h"

namespace FrameXr {
uint64_t GameTitleId(); // frame_xr.h (AzaharFrame fixd: the remembered level's game)
} // namespace FrameXr

// AzaharFrame menuux
namespace FrameXr::DynamicResolution {

namespace {
double Budget(const Second& s) {
    return s.budget_ms > 0.0 ? s.budget_ms : s.period_ms;
}
} // namespace

bool Controller::Bad(const Second& s) {
    // The GPU is the limit. Missed display frames with the GPU under budget are CPU-bound: a
    // lower resolution does nothing for them.
    return s.period_ms > 0.0 && s.gpu_frames >= kMinGpuFrames &&
           s.gpu_ms >= kBadBudget * Budget(s);
}

// AzaharFrame bfidr: the symptoms' window.
void SymptomWindow::Add(const Second& s) {
    Entry& e = entries[next];
    e.late = s.late_releases;
    e.lit = s.late_lit;
    e.slow = !SymptomWindow::NoMiss(s);
    next = (next + 1) % BfiRules::kWindow;
    n = std::min(n + 1, BfiRules::kWindow);
}

uint32_t SymptomWindow::LateReleases() const {
    uint32_t sum = 0;
    for (int i = 0; i < n; i++) {
        sum += entries[i].late;
    }
    return sum;
}

uint32_t SymptomWindow::LateLit() const {
    uint32_t sum = 0;
    for (int i = 0; i < n; i++) {
        sum += entries[i].lit;
    }
    return sum;
}

int SymptomWindow::SlowSeconds() const {
    int sum = 0;
    for (int i = 0; i < n; i++) {
        sum += entries[i].slow ? 1 : 0;
    }
    return sum;
}

bool SymptomWindow::Symptoms() const {
    // Over the whole window, however many seconds are in it: a burst of one second (a Load's
    // stall, the pacing's relock) is no trend.
    const double most = BfiRules::kLatePerSecond * BfiRules::kWindow;
    return LateReleases() > most || LateLit() > most || SlowSeconds() >= BfiRules::kSlowSeconds;
}

bool SymptomWindow::NoMiss(const Second& s) {
    if (s.period_ms <= 0.0) {
        return true;
    }
    // xrEndFrame blocked past the next refresh, or refreshes the loop never ended.
    const double rate = 1000.0 / s.period_ms * std::max(s.seconds, 0.0);
    return s.end_frame_max_ms <= BfiRules::kEndFramePeriods * s.period_ms &&
           (s.display_frames == 0 || s.display_frames >= BfiRules::kFramesShare * rate);
}

bool SymptomWindow::Clean(const Second& s) {
    return s.late_releases <= 1 && s.late_lit <= 1 && NoMiss(s);
}

double ScreenCoverage(const ScreenCover& c) { // AzaharFrame bfidr
    if (!(c.tan_w > 0.0 && c.tan_h > 0.0 && c.eye_tan_w > 0.0 && c.eye_tan_h > 0.0) ||
        c.eye_px_w == 0 || c.eye_px_h == 0) {
        return 0.0;
    }
    // The display pixels the screen covers on each axis, over the picture's at 1x.
    const double across = c.eye_px_w * (c.tan_w / c.eye_tan_w) / kTopWidth;
    const double up = c.eye_px_h * (c.tan_h / c.eye_tan_h) / kTopHeight;
    return kScreenOversample * std::max(across, up);
}

int ScreenFactor(const ScreenCover& c) { // AzaharFrame bfidr
    const double most = ScreenCoverage(c);
    return most > 0.0 ? std::max(1, static_cast<int>(std::floor(most + 1e-9))) : 0;
}

int CeilingHold::Next(double exact) { // AzaharFrame bfidr
    int factor = exact > 0.0 ? std::max(1, static_cast<int>(std::floor(exact + 1e-9))) : 0;
    if (now > 0 && factor > now && exact < factor + kCeilingMargin) {
        factor = now; // only just over a whole factor: not yet a higher one
    }
    if (factor == now) {
        candidate = factor;
        seen = 0;
        return now;
    }
    if (factor != candidate) {
        candidate = factor;
        seen = 0;
    }
    if (++seen >= kCeilingSeconds) {
        now = candidate;
        seen = 0;
    }
    return now;
}

double Controller::PixelRatio(int factor) { // AzaharFrame flash3
    const double f = std::max(1, factor);
    return ((f + 1.0) / f) * ((f + 1.0) / f);
}

double Controller::MeasuredUp(int factor) const { // AzaharFrame fixd
    return factor >= 1 && factor <= kMaxSteps ? up_ratio[factor] : 0.0;
}

double Controller::MeasuredDown(int factor) const { // AzaharFrame fixd
    return factor >= 1 && factor <= kMaxSteps ? down_ratio[factor] : 0.0;
}

double Controller::Cost(int factor) const { // AzaharFrame fixd
    if (factor < 1 || factor > kMaxSteps || cost_n[factor] < kCostSeconds) {
        return 0.0;
    }
    const int n = std::min(cost_n[factor], kCostKeep);
    float v[kCostKeep];
    std::copy(costs[factor], costs[factor] + n, v);
    std::nth_element(v, v + n / 2, v + n);
    return v[n / 2];
}

double Controller::CostRatio(int factor) const { // AzaharFrame fixd
    const double low = Cost(factor), high = Cost(factor + 1);
    return low > 0.0 && high > 0.0 ? high / low : 0.0;
}

double Controller::Ratio(int factor) const { // AzaharFrame fixd
    factor = std::max(1, factor);
    const double pixels = PixelRatio(factor);
    // What says the step is cheaper than its pixels: a step down's run against the seconds after
    // it, the medians of the two factors' seconds in this game.
    double ratio = pixels;
    if (MeasuredDown(factor) > 0.0) {
        ratio = std::min(ratio, MeasuredDown(factor));
    }
    if (CostRatio(factor) > 0.0) {
        ratio = std::min(ratio, std::max(kRatioMin, CostRatio(factor)));
    }
    // A step up's own measurement (the same scene a few seconds apart) is what it cost.
    return std::max(ratio, MeasuredUp(factor));
}

double Controller::PredictUp(double gpu_ms, int factor) const {
    // AzaharFrame fixd: by the ratio this game measured between the two factors (Ratio).
    return gpu_ms * Ratio(factor);
}

std::string Controller::RatioWhy(int factor) const { // AzaharFrame fixd
    factor = std::max(1, factor);
    const double r = Ratio(factor);
    if (r == PixelRatio(factor)) {
        return fmt::format("x{:.2f} by the pixels", r);
    }
    if (r == MeasuredUp(factor)) {
        return fmt::format("x{:.2f} measured at a step up", r);
    }
    if (r == MeasuredDown(factor)) {
        return fmt::format("x{:.2f} measured at a step down", r);
    }
    return fmt::format("x{:.2f} by the medians of {}x and {}x", r, factor, factor + 1);
}

bool Controller::Good(const Second& s, int factor) const {
    // AzaharFrame flash3: the next factor's cost, from this one's pixels to the next one's,
    // well under the bad line, so the step up holds. AzaharFrame fixd: or by the measured ratio.
    if (s.period_ms <= 0.0 || s.gpu_frames < kMinGpuFrames) {
        return false;
    }
    if (!XrRules::Room(s, factor)) { // AzaharFrame frameblack: the XR side's
        return false;
    }
    if (s.bfi) {
        // AzaharFrame bfidr: under the stricter line, in a second without symptoms.
        return SymptomWindow::Clean(s) && !window.Symptoms() &&
               PredictUp(s.gpu_ms, factor) < kUpBudget * BfiRules::kLine * s.period_ms;
    }
    return PredictUp(s.gpu_ms, factor) < kUpBudget * kBadBudget * Budget(s);
}

namespace {
bool FastForward(const Second& s) { // AzaharFrame bfidr
    return s.emu_frames > BfiRules::kGameRateMax * std::max(s.seconds, 0.0);
}
} // namespace

bool Controller::SymptomBad(const Second& s) const { // AzaharFrame bfidr
    if (!s.bfi || symptom_hold > 0 || FastForward(s) || s.period_ms <= 0.0 ||
        s.gpu_frames < kMinGpuFrames) {
        return false;
    }
    return s.gpu_ms >= BfiRules::kLine * s.period_ms ||
           (s.gpu_ms >= BfiRules::kBusyShare * s.period_ms && window.Symptoms());
}

// AzaharFrame frameblack
double XrRules::RepeatShare(const Second& s) {
    const uint32_t n = s.xr_draws + s.xr_repeats;
    return n > 0 ? static_cast<double>(s.xr_repeats) / n : 0.0;
}

bool XrRules::Pressed(const Second& s) {
    if (FastForward(s) || s.period_ms <= 0.0) {
        return false;
    }
    const bool load = s.emu_gpu_ms > 0.0 && s.emu_gpu_ms + s.xr_pass_ms >= kLoadLine * s.period_ms;
    if (s.xr_draws + s.xr_repeats < kMinRefreshes) {
        // Quads (no pass): the game frame's GPU time alone, with the game running.
        return load && s.emu_frames >= kMinGameFrames * std::max(s.seconds, 0.0);
    }
    return load || RepeatShare(s) >= kRepeatShare;
}

double XrRules::PredictLoad(const Second& s, int factor) {
    return s.emu_gpu_ms > 0.0 ? s.emu_gpu_ms * Controller::PixelRatio(factor) + s.xr_pass_ms : 0.0;
}

bool XrRules::Room(const Second& s, int factor) {
    if (s.xr_draws + s.xr_repeats >= kMinRefreshes && RepeatShare(s) > kUpRepeatShare) {
        return false;
    }
    return s.emu_gpu_ms <= 0.0 || PredictLoad(s, factor) < kLoadLine * s.period_ms;
}

double FastRules::BudgetMs(const Second& s) {
    const double seconds = std::max(s.seconds, 0.0);
    if (s.bfi || s.sixty_fps || s.period_ms <= 0.0 || FastForward(s) ||
        s.gpu_frames < Controller::kMinGpuFrames || s.emu_frames < kFullSpeed * seconds ||
        s.gpu_frames > kPictureRate * seconds ||
        s.display_frames < kPressedShare * (1000.0 / s.period_ms) * seconds) {
        return 0.0;
    }
    return std::max(s.period_ms, kBudgetShare * 1000.0 / 30.0);
}

bool FastRules::Starved(const Second& s) {
    return !FastForward(s) && s.period_ms > 0.0 && s.emu_frames > 0 &&
           s.display_frames < kStarvedShare * (1000.0 / s.period_ms) * std::max(s.seconds, 0.0);
}

bool FastRules::Pressed(const Second& s) {
    if (FastForward(s) || s.period_ms <= 0.0 || s.emu_frames == 0 || s.gpu_frames == 0 ||
        s.late_releases < kLateShare * s.emu_frames) {
        return false;
    }
    return Controller::Bad(s) ||
           (s.display_frames < kPressedShare * (1000.0 / s.period_ms) * std::max(s.seconds, 0.0) &&
            s.gpu_ms >= kPressedGpu * s.period_ms);
}

bool FastRules::Easy(const Second& s) {
    return s.gpu_frames >= Controller::kMinGpuFrames && 2 * s.gpu_frames >= s.emu_frames &&
           s.gpu_ms < kEasyGpu * s.period_ms && s.late_releases < kLateShare * s.emu_frames;
}

bool Controller::Blocked(int level) const { // AzaharFrame fixd
    return level >= 0 && level < kMaxSteps && now < blocked_until[level];
}

// AzaharFrame fixd: a step was taken from `from_factor`, whose cost was `from_cost` (the run of
// seconds that led to it): the first judged seconds after its settle measure the new factor.
void Controller::StepDone(bool down, int from_factor, double from_cost) {
    last_step = down ? 1 : -1;
    held = 0;
    if (down) { // AzaharFrame bfidr: the window is the factor stepped from
        step_window = window;
    }
    window.Clear();
    XrClear(); // AzaharFrame frameblack
    symptom_bad = 0;
    run_sum = 0.0;
    run_n = 0;
    measure_from = from_cost > 0.0 ? from_factor : 0;
    measure_down = down;
    measure_cost = from_cost;
    measure_sum = 0.0;
    measure_n = 0;
}

/// A step down from `level`: whether it was a step up that could not be held, which then waits.
bool Controller::FailedUp(int level) {
    if (now - last_up > kFailWindow) {
        return false;
    }
    // The step up to this level could not be held: wait before trying it again,
    // longer each time (AzaharFrame fixd), and after kFailsForGame not again in this
    // game.
    failed[level]++;
    blocked_until[level] = failed[level] >= kFailsForGame
                               ? 1e18
                               : now + kRetryWait * std::pow(double(kRetryGrowth), failed[level] - 1);
    last_up = -1e9;
    return true;
}

/// FastRules, for a judged second: true when the second was theirs (the rest does not judge it).
bool Controller::JudgeFast(const Second& s, int factor, int max_drop) {
    const bool holding = fast_hold > 0;
    if (holding) {
        fast_hold--;
    }
    const bool is_starved = FastRules::Starved(s);
    if (is_starved && FastRules::Easy(s)) {
        bad = good = 0;
        if (holding || ++stalled < FastRules::kStalledSeconds) {
            starved = pressed = 0;
            return true;
        }
        starved = FastRules::kStarvedSeconds;
    }
    stalled = 0;
    if (!is_starved && !FastRules::Pressed(s)) {
        starved = pressed = 0;
        return false;
    }
    bad = good = 0;
    if (holding) {
        starved = pressed = 0;
        return true;
    }
    starved = is_starved ? starved + 1 : 0;
    pressed++;
    const bool jump = is_starved && (starved >= FastRules::kStarvedSeconds ||
                                     (s.gpu_frames > 0 &&
                                      s.gpu_ms >= FastRules::kStarvedGpu * s.period_ms));
    const int level = Drop();
    if ((!jump && pressed < FastRules::kPressedSeconds) || level >= max_drop) {
        return true;
    }
    if (!FailedUp(level)) {
        blocked_until[level] = std::max(blocked_until[level], now + kRetryWait);
    }
    drop = std::min(max_drop, level + (jump ? std::max(1, factor - HalfFactor(factor)) : 1));
    starved = pressed = 0;
    settle = SettleSeconds();
    hold = kHoldAfterDown;
    StepDone(true, factor, 0.0); // its seconds' GPU times are no cost to measure by
    last_fast = jump ? Fast::Starved : Fast::Pressed;
    return true;
}

// AzaharFrame fixd: a judged second at `factor` after a step: when kMeasureSeconds are in, the
// two factors' costs (the same scene, a few seconds apart) give their ratio.
//   - After a step up (a good run at the lower factor): the ratio as measured, up to
//     kRatioOverPixels times the pixels'. The higher one at the bad line (the step up failed) is
//     a ratio at least that large, so it never lowers what was measured before.
//   - After a step down, the higher factor's run was the GPU behind: its time is that factor's
//     cost plus the wait behind earlier work, so the ratio is at most what it measures. It only
//     ever says the step is cheaper than thought (under the pixels' ratio, or under the kept
//     one): a heavy scene that passes as it steps down cannot block the step back up.
void Controller::Measure(const Second& s, int factor) {
    if (measure_from == 0 || s.gpu_frames < kMinGpuFrames) {
        return;
    }
    if (std::abs(factor - measure_from) != 1) {
        measure_from = 0; // not the factor next to it (the ceiling moved): nothing to compare
        return;
    }
    measure_sum += s.gpu_ms;
    if (++measure_n < kMeasureSeconds) {
        return;
    }
    const double now_cost = measure_sum / measure_n;
    const int low = std::min(factor, measure_from);
    const double cost_low = factor == low ? now_cost : measure_cost;
    const double cost_high = factor == low ? measure_cost : now_cost;
    const double line = kBadBudget * Budget(s);
    measure_from = 0;
    if (cost_low <= 0.0 || cost_low >= line || low < 1 || low > kMaxSteps) {
        return;
    }
    if (measure_down) {
        double& kept = down_ratio[low];
        const double r = std::clamp(cost_high / cost_low, kRatioMin, PixelRatio(low));
        if (r < (kept > 0.0 ? kept : PixelRatio(low))) {
            kept = kept > 0.0 ? 0.5 * (kept + r) : r;
        }
        return;
    }
    const double r = std::clamp(cost_high / cost_low, kRatioMin, kRatioOverPixels * PixelRatio(low));
    double& kept = up_ratio[low];
    if (cost_high >= line && kept >= r) {
        return;
    }
    kept = kept > 0.0 ? 0.5 * (kept + r) : r;
}


int Controller::Judge(const Second& second, int max_drop, int min_drop) {
    Second s = second;
    s.budget_ms = fast ? FastRules::BudgetMs(second) : 0.0;
    last_step = 0; // AzaharFrame fixd
    last_symptoms = false; // AzaharFrame bfidr
    last_fast = Fast::None;
    last_xr = false; // AzaharFrame frameblack
    now += std::max(0.0, s.seconds);
    max_drop = std::clamp(max_drop, 0, kMaxSteps - 1);
    drop = std::min(drop, max_drop);
    if (!s.live) {
        Reset(); // no game: the next one starts from the setting (or its remembered level)
        return drop;
    }
    // AzaharFrame bfidr: the screen's ceiling. A move of the factor drawn is the step's own
    // hitch (not judged), and the seconds before are another factor's: nothing measured, the
    // streaks and the symptoms start again.
    const int shown_before = Drop();
    min_drop_ = std::clamp(min_drop, 0, max_drop);
    if (Drop() != shown_before) {
        held = 0;
        measure_from = 0;
        bad = good = symptom_bad = 0;
        window.Clear();
        XrClear(); // AzaharFrame frameblack
        starved = pressed = 0;
        settle = SettleSeconds();
    }
    if (s.emu_frames == 0 || s.seconds <= 0.0 || s.period_ms <= 0.0) {
        bad = good = 0; // paused or the menu: nothing to judge, the streaks start again
        symptom_bad = 0; // AzaharFrame bfidr: and the return's relock is not judged
        symptom_hold = std::max(symptom_hold, BfiRules::kAfterPause);
        window.Clear();
        XrClear(); // AzaharFrame frameblack
        if (fast && s.seconds > 0.0 && s.period_ms > 0.0 &&
            s.display_frames < FastRules::kStarvedShare * 1000.0 / s.period_ms * s.seconds) {
            return Drop(); // so far behind that no game frame came out: no pause (its frames hold)
        }
        starved = pressed = 0;
        fast_hold = std::max(fast_hold, FastRules::kAfterPause);
        return Drop();
    }
    if (settle > 0) {
        settle--;
        return Drop();
    }
    held++; // AzaharFrame fixd
    const bool holding = hold > 0; // AzaharFrame ui2
    if (holding) {
        hold--;
    }
    // AzaharFrame flash3: the factor drawn now (without one, the steps down to 1x).
    const int factor = s.factor > 0 ? s.factor : max_drop + 1 - Drop();
    // AzaharFrame frameblack: the XR side (XrRules), on every product, before the other rules.
    // Not in BfiRules::kAfterStart judged seconds after a start or a Load, nor kAfterPause after
    // a pause (the shader cache's and the pacing's own burst).
    xr_window[xr_next] = symptom_hold == 0 && XrRules::Pressed(s);
    xr_next = (xr_next + 1) % XrRules::kWindow;
    xr_n = std::min(xr_n + 1, XrRules::kWindow);
    if (XrPressed() >= XrRules::kDownSeconds && Drop() < max_drop) {
        const int level = Drop();
        if (!FailedUp(level)) {
            blocked_until[level] = std::max(blocked_until[level], now + kRetryWait);
        }
        drop = level + 1;
        bad = good = 0;
        starved = pressed = 0;
        settle = SettleSeconds();
        hold = kHoldAfterDown;
        StepDone(true, factor, 0.0); // the GPU behind is not what it stepped for: nothing to measure
        last_xr = true;
        return Drop();
    }
    if (fast && JudgeFast(s, factor, max_drop)) {
        return Drop();
    }
    Measure(s, factor); // AzaharFrame fixd
    if (s.gpu_frames >= kMinGpuFrames && factor >= 1 && factor <= kMaxSteps) { // AzaharFrame fixd
        costs[factor][cost_n[factor] % kCostKeep] = static_cast<float>(s.gpu_ms);
        cost_n[factor]++;
    }
    // AzaharFrame bfidr: with Black Frame Insertion its symptoms count too (BfiRules).
    // AzaharFrame bfidr: a start's, a Load's or a pause's own burst is not judged by these rules
    const bool held = symptom_hold > 0;
    if (!s.bfi || held) {
        window.Clear();
    } else if (!FastForward(s)) {
        window.Add(s);
    }
    const bool symptoms = SymptomBad(s);
    if (held) {
        symptom_hold--;
    }
    if (Bad(s) || symptoms) {
        if (bad == 0) { // AzaharFrame fixd: a new run, its cost from here
            run_sum = 0.0;
            run_n = 0;
        }
        run_sum += s.gpu_ms;
        run_n++;
        good = 0;
        symptom_bad = symptoms ? symptom_bad + 1 : 0; // AzaharFrame bfidr
        const bool by_symptoms = symptom_bad >= BfiRules::kDownAfter;
        if ((++bad >= kDownAfter || by_symptoms) && Drop() < max_drop) {
            const int level = Drop(); // the level it leaves (bfidr: with the ceiling)
            FailedUp(level);
            const double cost = run_sum / run_n;
            drop = level + 1;
            bad = 0;
            settle = SettleSeconds();
            hold = kHoldAfterDown; // AzaharFrame ui2
            StepDone(true, factor, cost);
            last_symptoms = by_symptoms; // AzaharFrame bfidr
        }
    } else {
        // AzaharFrame flash3: any second that is not bad ends a bad run (only a good one did).
        bad = 0;
        symptom_bad = 0; // AzaharFrame bfidr
        if (Good(s, factor) && !holding) {
            if (good == 0) { // AzaharFrame fixd: a new run
                run_sum = 0.0;
                run_n = 0;
            }
            run_sum += s.gpu_ms;
            run_n++;
            // AzaharFrame bfidr: not over the screen's ceiling.
            if (++good >= kUpAfter && drop > min_drop_ && now >= blocked_until[drop - 1]) {
                const double cost = run_sum / run_n;
                drop--;
                good = 0;
                settle = SettleSeconds();
                last_up = now;
                StepDone(false, factor, cost);
            }
        } else {
            good = 0; // neither (or good while it holds): the good seconds must come in a row
        }
    }
    return Drop();
}

void Controller::Reset() {
    *this = Controller{fast};
    fast_hold = FastRules::kAfterStart;
}

void Controller::Start(int steps, bool same_game) { // AzaharFrame fixd
    if (same_game) {
        Controller fresh{fast};
        std::copy(std::begin(up_ratio), std::end(up_ratio), fresh.up_ratio);
        std::copy(std::begin(down_ratio), std::end(down_ratio), fresh.down_ratio);
        std::copy(&costs[0][0], &costs[0][0] + (kMaxSteps + 1) * kCostKeep, &fresh.costs[0][0]);
        std::copy(std::begin(cost_n), std::end(cost_n), fresh.cost_n);
        *this = fresh;
    } else {
        Reset();
    }
    drop = std::clamp(steps, 0, kMaxSteps - 1);
    if (drop > 0) {
        settle = SettleSeconds();
        hold = kHoldAfterDown;
    }
    fast_hold = FastRules::kAfterStart;
    symptom_hold = BfiRules::kAfterStart; // AzaharFrame bfidr
}

void Controller::Resume() { // AzaharFrame ui2
    bad = good = 0;
    symptom_bad = 0; // AzaharFrame bfidr
    window.Clear();
    XrClear(); // AzaharFrame frameblack
    starved = pressed = 0;
    fast_hold = FastRules::kAfterStart;
    settle = drop > 0 ? SettleSeconds() : 0; // the step back down is a hitch of its own
    hold = drop > 0 ? kHoldAfterDown : 0;
    measure_from = 0; // AzaharFrame fixd: the seconds before are not this scene's
}

// AzaharFrame fixd: the remembered levels' file. AzaharFrame bfidr: "<title> <factor> bfi" for
// the level with Black Frame Insertion.
std::string FormatStore(const LevelList& levels) {
    std::map<LevelKey, int> sorted(levels.begin(), levels.end());
    std::string out;
    for (const auto& [key, factor] : sorted) {
        if (key.first != 0 && factor >= 1) {
            static constexpr const char* kWords[8] = {"",    " bfi",   " 60",   " bfi60", // kiuhs3a
                                                     " 3d", " bfi3d", " 603d", " bfi603d"};
            char line[48];
            std::snprintf(line, sizeof(line), "%016" PRIX64 " %d%s\n", key.first, factor,
                          kWords[key.second & 7]);
            out += line;
        }
    }
    return out;
}

LevelList ParseStore(const std::string& text) {
    std::map<LevelKey, int> levels;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        char hex[17] = {};
        int factor = 0;
        char word[8] = {};
        char extra = 0;
        const int n = std::sscanf(line.c_str(), "%16[0-9A-Fa-f] %d %7s %c", hex, &factor, word,
                                  &extra);
        std::string_view mode = n == 3 ? std::string_view(word) : std::string_view();
        const bool depth = mode.ends_with("3d");
        if (depth) {
            mode.remove_suffix(2);
        }
        const bool bfi = mode == "bfi" || mode == "bfi60";
        const bool sixty = mode == "60" || mode == "bfi60"; // AzaharFrame kiuhs3a
        if ((n != 2 && !bfi && !sixty && !(depth && mode.empty())) || std::string_view(hex).size() != 16 || factor < 1 ||
            factor > 16) {
            continue; // not a line this build reads
        }
        const uint64_t title = std::strtoull(hex, nullptr, 16);
        if (title != 0) {
            levels[{title, LevelMode(bfi, sixty, depth)}] = factor;
        }
    }
    return {levels.begin(), levels.end()};
}

namespace {

std::mutex g_mutex;
Controller g_controller{kFastSteps};
bool g_installed = false;
// AzaharFrame fixd: the remembered levels (read once), where they live, and a start from the
// remembered level waiting for the renderer's factor (VR started in a game).
LevelStore g_store;
bool g_store_set = false;
std::map<LevelKey, int> g_levels;
bool g_levels_loaded = false;
bool g_pending_start = false;
constexpr const char* kScreensOff = "the game's screens are off: a start, a stop or a Load";
const char* g_pending_why = "VR started in a game";

std::string StorePath() {
    return FileUtil::GetUserPath(FileUtil::UserPath::UserDir) + kStoreFile;
}

LevelStore FileStore() {
    LevelStore s;
    s.load = [] {
        std::string text;
        FileUtil::ReadFileToString(true, StorePath(), text);
        return ParseStore(text);
    };
    s.save = [](LevelList levels) {
        // Off the XR thread (an fsync), the newest list last.
        static std::mutex write_mutex;
        static std::atomic<uint64_t> issued{0};
        static uint64_t written = 0;
        const uint64_t mine = ++issued;
        std::thread([mine, levels = std::move(levels)] {
            std::scoped_lock lock{write_mutex};
            if (mine < written) {
                return;
            }
            written = mine;
            if (!Common::WriteFileAtomic(StorePath(), FormatStore(levels))) {
                LOG_WARNING(Frontend, "xr: Dynamic Resolution: could not save the remembered levels");
            }
        }).detach();
    };
    s.title = [] { return FrameXr::GameTitleId(); };
    return s;
}

LevelStore& Store() {
    if (!g_store_set) {
        g_store = FileStore();
        g_store_set = true;
    }
    return g_store;
}

void LoadLevels() {
    if (g_levels_loaded) {
        return;
    }
    g_levels_loaded = true;
    if (Store().load) {
        for (const auto& [key, factor] : Store().load()) {
            g_levels[key] = factor;
        }
    }
}

uint64_t Title() {
    return Store().title ? Store().title() : 0;
}

int RememberedLocked(uint64_t title, int mode) {
    if (title == 0) {
        return 0; // no game (or homebrew without a title ID): nothing to read
    }
    LoadLevels();
    const auto it = g_levels.find({title, mode});
    return it != g_levels.end() ? it->second : 0;
}

void Remember(uint64_t title, int mode, int factor) {
    g_levels[{title, mode}] = factor;
    if (Store().save) {
        Store().save({g_levels.begin(), g_levels.end()});
    }
}
// AzaharFrame ui2: the controller as it was when the setting went off in this game, and the
// setting as NoteSecond last saw it (a change from elsewhere, Azahar's window, counts too).
Controller g_saved{kFastSteps};
uint64_t g_measured_title = 0; ///< AzaharFrame fixd: the game g_controller has measured
bool g_measured_sixty = false; ///< AzaharFrame kiuhs3a: at 60 FPS
bool g_measured_depth = false; ///< with Layer Depth
bool g_have_saved = false;
bool g_was_on = false;
CeilingHold g_ceiling; ///< AzaharFrame bfidr: the screen's ceiling (the Full modes)
bool g_bfi_logged = false; ///< AzaharFrame bfidr: Black Frame Insertion's rules last logged on
/// AzaharFrame bfidr: the level in use is the one with Black Frame Insertion (Second::bfi_asked)
bool g_bfi_level = false;
bool g_sixty_level = false; ///< AzaharFrame kiuhs3a: the level in use is one at 60 FPS
bool g_depth_level = false; ///< the level in use is one with Layer Depth (Second::depth)
int LevelModeNow() {
    return LevelMode(g_bfi_level, g_sixty_level, g_depth_level);
}
/// AzaharFrame bfikit: judged seconds in a row at this level that Black Frame Insertion flashed
/// (Second::bfi). A level held kRememberAfter seconds is kept as the game's level with it only
/// when it held under its rules: asked for but not flashing (held for a 30 fps game, as Kid
/// Icarus always is), the seconds are judged by the line without it, so "6x remembered with Black
/// Frame Insertion (held 60 s)" was a level it never flashed at.
int g_bfi_flash_run = 0;

void Publish(int drop) {
    VideoCore::DynamicResolution::g_drop.store(static_cast<u32>(std::max(0, drop)),
                                              std::memory_order_relaxed);
}

// AzaharFrame flash3: every change of the level is logged ("xr: Dynamic Resolution: "), also the
// ones that are not a judged step (turned off, a new game or setting with steps taken off).
void LogBack(int before, const char* why) {
    if (before == 0) {
        return;
    }
    const u32 base = VideoCore::DynamicResolution::g_base.load(std::memory_order_relaxed);
    if (base > 1) {
        LOG_INFO(Frontend, "xr: Dynamic Resolution: {}x (was {}x; {})", base,
                 base > static_cast<u32>(before) ? base - before : 1, why);
    } else {
        LOG_INFO(Frontend, "xr: Dynamic Resolution: the full factor (was {} steps under it; {})",
                 before, why);
    }
}

// AzaharFrame ui2: the setting's change, under g_mutex.
void TurnOff() {
    LogBack(g_controller.Drop(), "turned off"); // AzaharFrame flash3
    g_saved = g_controller;
    g_have_saved = true;
    g_controller.Reset();
    Publish(0);
}

void TurnOn() {
    if (g_have_saved) {
        const int before = g_controller.Drop();
        g_controller = g_saved;
        g_controller.Resume();
        g_have_saved = false;
        Publish(g_controller.Drop());
        if (g_controller.Drop() != before) {
            LOG_INFO(Frontend, "xr: Dynamic Resolution: on again, {} steps under the setting as before",
                     g_controller.Drop());
        }
    } else { // AzaharFrame fixd: nothing kept from this game: its remembered level, if any
        g_pending_start = true;
        g_pending_why = "turned on";
    }
}

void ResetLocked(const char* why) {
    LogBack(g_controller.Drop(), why); // AzaharFrame flash3
    g_controller.Reset();
    g_ceiling = {}; // AzaharFrame bfidr
    g_bfi_logged = false;
    g_have_saved = false;
    g_bfi_flash_run = 0; // AzaharFrame bfikit
    Publish(0);
}

// AzaharFrame fixd: a game's start or a Load (its screens off), or VR started in a game: from
// the level remembered for the game, else from the setting. Logged as what it is.
void StartLocked(int base, int max_drop, const char* when) {
    g_bfi_flash_run = 0; // AzaharFrame bfikit: a start counts its flashing seconds afresh
    const int before = g_controller.Drop();
    const uint64_t title = Title();
    // AzaharFrame bfidr: the level of the mode in use; with Black Frame Insertion and none of
    // its own yet, the one without it (a step for it only ever goes lower).
    // AzaharFrame kiuhs3a: at 60 FPS with none of its own, the one at 30 (never the other way).
    int remembered = RememberedLocked(title, LevelModeNow());
    for (const int mode : {LevelMode(false, g_sixty_level), LevelMode(g_bfi_level, false), 0}) {
        if (remembered == 0) {
            remembered = RememberedLocked(title, mode);
        }
    }
    // With Layer Depth and none of its own: from half the factor, never over the level without it.
    const bool depth_start =
        g_depth_level && RememberedLocked(title, LevelModeNow()) == 0 &&
        (remembered == 0 || remembered > DepthStart(base));
    if (depth_start) {
        remembered = DepthStart(base);
    }
    const int steps = StartDrop(base, remembered, max_drop);
    // A Load or a Restart keeps what this game measured; another game starts from nothing.
    g_controller.Start(steps, title != 0 && title == g_measured_title &&
                                  g_measured_sixty == g_sixty_level &&
                                  g_measured_depth == g_depth_level);
    g_measured_depth = g_depth_level;
    g_measured_title = title;
    g_measured_sixty = g_sixty_level;
    Publish(steps);
    if (steps != before && base > 0) {
        const auto at = [base](int d) { return base > d ? base - d : 1; };
        if (depth_start) {
            LOG_INFO(Frontend, "xr: Dynamic Resolution: {}x (was {}x; Layer Depth's first level; {})",
                     at(steps), at(before), when);
        } else if (steps > 0) {
            LOG_INFO(Frontend, "xr: Dynamic Resolution: {}x (was {}x; back to the level remembered "
                               "for this game; {})",
                     at(steps), at(before), when);
        } else {
            LOG_INFO(Frontend, "xr: Dynamic Resolution: {}x (was {}x; reset to the setting; {})",
                     at(steps), at(before), when);
        }
    }
}

} // namespace

void SetLevelStore(LevelStore store) { // AzaharFrame fixd
    std::scoped_lock lock{g_mutex};
    g_store = std::move(store);
    g_store_set = true;
    g_levels.clear();
    g_levels_loaded = false;
}

int RememberedFactor(uint64_t title, bool bfi, bool sixty, bool depth) { // AzaharFrame fixd
    std::scoped_lock lock{g_mutex};
    return RememberedLocked(title, LevelMode(bfi, sixty, depth));
}

void Install() {
    std::scoped_lock lock{g_mutex};
    ResetLocked("VR started");
    g_installed = true;
    g_bfi_level = false; // AzaharFrame bfidr: the first second with a game says which
    g_sixty_level = false; // AzaharFrame kiuhs3a: the same
    g_depth_level = false; // the same
    g_was_on = Settings::values.vr_dynamic_resolution.GetValue();
    VideoCore::DynamicResolution::g_on.store(g_was_on); // AzaharFrame frameblack: the GPU timer
    g_pending_start = true; // AzaharFrame fixd: a game running already starts at its level
    g_pending_why = "VR started in a game";
}

void SetFastSteps(bool on) {
    std::scoped_lock lock{g_mutex};
    static bool now = kFastSteps;
    if (on == now) {
        return;
    }
    now = on;
    g_controller = Controller{on};
    g_saved = Controller{on};
    g_have_saved = false;
    Publish(0);
}

void Uninstall() {
    std::scoped_lock lock{g_mutex};
    ResetLocked("VR stopped");
    g_installed = false;
    VideoCore::DynamicResolution::g_on.store(false); // AzaharFrame frameblack
}

void NoteSecond(const Second& s) {
    std::scoped_lock lock{g_mutex};
    if (!g_installed) {
        return;
    }
    const bool on = Settings::values.vr_dynamic_resolution.GetValue();
    VideoCore::DynamicResolution::g_on.store(on); // AzaharFrame frameblack: the GPU timer, live
    if (on != g_was_on) { // AzaharFrame ui2: changed where SetEnabled did not see it
        g_was_on = on;
        if (on) {
            TurnOn();
        } else if (!g_have_saved) {
            TurnOff();
        }
    }
    if (!on) {
        if (!s.live) { // AzaharFrame fixd: a game started or stopped while it was off: the copy
            g_have_saved = false; // is another game's (ui2 meant a new game to drop it)
            g_controller.Reset();
        }
        return;
    }
    // The factor the renderer works out (Internal Resolution, with the immersive modes' own
    // steps) is the ceiling; the floor is FloorFactor's (1x, or the setting with
    // kFloorAtSetting); at Internal Resolution 1x nothing is taken off.
    const u32 base = VideoCore::DynamicResolution::g_base.load(std::memory_order_relaxed);
    const int setting = static_cast<int>(Settings::RunningGraphics().resolution_factor.GetValue());
    const int max_drop =
        FloorDrop(static_cast<int>(base),
                  MaxDrop(static_cast<int>(base), setting, kFloorAtSetting, s.sixty_fps), // kiuhs3a
                  kFastSteps && s.n3ds);
    // AzaharFrame fixd: no game on view (a game starting, stopping or loaded: session 651's
    // Load Anyway at 1818 s was logged as a step up from 0 game frames): from the level
    // remembered for the game, else from the setting; VR started in a game: the same, once the
    // renderer's factor is known.
    // The renderer's factor may still be the last game's while the screens are off: the start
    // is worked out again from the first second with a picture.
    if (!s.live) {
        g_pending_start = true;
        g_pending_why = kScreensOff;
        g_ceiling = {}; // AzaharFrame bfidr
        g_sixty_level = s.sixty_fps;
        g_depth_level = s.depth;
        StartLocked(static_cast<int>(base), max_drop, kScreensOff);
        return;
    }
    // AzaharFrame bfidr: Black Frame Insertion asked for or not: that mode's level, at once.
    const bool rate_switch = s.sixty_fps != g_sixty_level; // AzaharFrame kiuhs3a
    const bool depth_switch = s.depth != g_depth_level;
    const bool level_switch = s.bfi_asked != g_bfi_level || rate_switch || depth_switch;
    g_bfi_level = s.bfi_asked;
    g_sixty_level = s.sixty_fps;
    g_depth_level = s.depth;
    if ((g_pending_start || level_switch) && base > 0) {
        StartLocked(static_cast<int>(base), max_drop,
                    g_pending_start  ? g_pending_why
                    : rate_switch    ? (g_sixty_level ? "60 FPS: its own level for this game"
                                                      : "30 FPS: the level without 60 FPS")
                    : depth_switch   ? (g_depth_level ? "Layer Depth on: its own level for this game"
                                                      : "Layer Depth off: the level without it")
                    : g_bfi_level ? "Black Frame Insertion on: its own level for this game"
                                  : "Black Frame Insertion off: the level without it");
        g_pending_start = false;
    }
    if (s.bfi != g_bfi_logged && max_drop > 0) { // AzaharFrame bfidr
        g_bfi_logged = s.bfi;
        if (s.bfi) {
            LOG_INFO(Frontend,
                     "xr: Dynamic Resolution: Black Frame Insertion's rules on (down after {} "
                     "seconds with GPU behind at {:.1f} ms or more, late pictures or compositor "
                     "misses, up under {:.1f} ms predicted)",
                     BfiRules::kDownAfter, BfiRules::kLine * s.period_ms,
                     Controller::kUpBudget * BfiRules::kLine * s.period_ms);
        } else {
            LOG_INFO(Frontend, "xr: Dynamic Resolution: Black Frame Insertion's rules off");
        }
    }
    const int before = g_controller.Drop();
    Second judged = s;
    judged.factor = base > static_cast<u32>(before) ? static_cast<int>(base) - before : 1;
    // AzaharFrame fixd: the prediction and the ratio it used, before the step (for the log)
    const double predicted = g_controller.PredictUp(s.gpu_ms, judged.factor);
    const std::string ratio_why = g_controller.RatioWhy(judged.factor);
    // AzaharFrame bfidr: no factor over what the screen can show (ScreenFactor, held
    // CeilingHold::kCeilingSeconds; in every Full mode, the owner, 2026-11-17); never under the
    // floor (the setting).
    const int ceiling = g_ceiling.Next(s.screen_factor);
    int min_drop = 0;
    if (ceiling > 0 && base > 0) {
        const int top = std::max(FloorFactor(static_cast<int>(base), setting),
                                 std::min(static_cast<int>(base), ceiling));
        min_drop = std::clamp(static_cast<int>(base) - top, 0, max_drop);
    }
    const int drop = g_controller.Judge(judged, max_drop, min_drop);
    // AzaharFrame bfikit: the flashing seconds at this level (a new level, or the other one, or a
    // second it did not flash, starts the run again).
    g_bfi_flash_run = (drop != before || level_switch || !s.bfi) ? 0 : g_bfi_flash_run + 1;
    const auto at = [base](int d) { return base > static_cast<u32>(d) ? static_cast<int>(base) - d : 1; };
    if (drop != before) {
        Publish(drop);
        // AzaharFrame flash3: why (a step up gives the cost it predicted for the new factor).
        // AzaharFrame fixd: a change that is no step is the ceiling or the floor moving.
        std::string why;
        if (g_controller.LastStep() > 0 && g_controller.LastStepSymptoms()) {
            // AzaharFrame bfidr: what the window held
            const SymptomWindow& w = g_controller.StepWindow();
            why = fmt::format("{} bad seconds in a row with Black Frame Insertion (GPU behind "
                              "at {:.1f} ms or more, or with it over {:.1f} ms: {} late releases, "
                              "{} late pictures lit again, {} seconds with a compositor miss in "
                              "the last {} s)",
                              BfiRules::kDownAfter, BfiRules::kLine * s.period_ms,
                              BfiRules::kBusyShare * s.period_ms, w.LateReleases(), w.LateLit(),
                              w.SlowSeconds(), w.Size());
        } else if (g_controller.LastStep() > 0 && g_controller.LastStepXr()) {
            // AzaharFrame frameblack
            why = fmt::format("{} of the last {} seconds with the XR side pressed ({} refreshes "
                              "shown again of {}{}){}",
                              XrRules::kDownSeconds, XrRules::kWindow, s.xr_repeats,
                              s.xr_draws + s.xr_repeats,
                              s.emu_gpu_ms > 0.0
                                  ? fmt::format(", emulator GPU {:.1f} ms a game frame, XR pass "
                                                "{:.1f} ms",
                                                s.emu_gpu_ms, s.xr_pass_ms)
                                  : std::string{},
                              s.emu_gpu_ms > 0.0 ? "" : "; emulator GPU not measured");
        } else if (g_controller.LastStepFast() == Controller::Fast::Starved) {
            why = "the headset's frames starved";
        } else if (g_controller.LastStepFast() == Controller::Fast::Pressed) {
            why = fmt::format("{} seconds in a row with the GPU the limit, {} of {} game frames late "
                              "in the last",
                              FastRules::kPressedSeconds, s.late_releases, s.emu_frames);
        } else if (g_controller.LastStep() > 0) {
            why = fmt::format("{} bad seconds in a row", Controller::kDownAfter);
        } else if (g_controller.LastStep() < 0) {
            why = fmt::format("{} good seconds in a row, predicted {:.1f} ms at the new factor ({})",
                              Controller::kUpAfter, predicted, ratio_why);
        } else if (g_controller.Ceilinged()) { // AzaharFrame bfidr
            why = fmt::format("the screen shows no more than {}x", ceiling);
        } else {
            why = "the ceiling or the floor moved (Internal Resolution, the immersive mode or the "
                  "screen's size)";
        }
        LOG_INFO(Frontend,
                 "xr: Dynamic Resolution: {}x (was {}x; {}; {} display frames in {:.1f} s at "
                 "{:.2f} ms, GPU {:.1f} ms behind over {} of {} game frames)",
                 at(drop), at(before), why, s.display_frames, s.seconds, s.period_ms, s.gpu_ms,
                 s.gpu_frames, s.emu_frames);
    }
    // AzaharFrame fixd: the game's level from now on: one it stepped down to (the one above
    // could not be held), or one it held kRememberAfter judged seconds (a step up that held).
    const uint64_t title = Title();
    const bool stepped_down = g_controller.LastStep() > 0;
    // AzaharFrame bfidr: not a level the screen's ceiling holds (the seconds did not decide it).
    // AzaharFrame bfikit: with Black Frame Insertion's level, a hold counts only flashing seconds.
    const bool held_long = g_controller.Held() >= kRememberAfter && !g_controller.Ceilinged() &&
                           (!g_bfi_level || g_bfi_flash_run >= kRememberAfter);
    if (title != 0 && max_drop > 0 && (stepped_down || held_long)) {
        const int factor = at(g_controller.OwnDrop());
        if (RememberedLocked(title, LevelModeNow()) != factor) {
            Remember(title, LevelModeNow(), factor);
            const char* mode = g_bfi_level && g_sixty_level ? " at 60 FPS with Black Frame Insertion"
                               : g_sixty_level ? " at 60 FPS" // kiuhs3a
                               : g_bfi_level   ? " with Black Frame Insertion" // bfidr
                               : g_depth_level ? " with Layer Depth"
                                               : "";
            if (stepped_down) {
                LOG_INFO(Frontend, "xr: Dynamic Resolution: {}x remembered for this game{} (stepped down to it)",
                         factor, mode);
            } else {
                LOG_INFO(Frontend, "xr: Dynamic Resolution: {}x remembered for this game{} (held {} s)",
                         factor, mode, g_controller.Held());
            }
        }
    }
}

int Drop() {
    std::scoped_lock lock{g_mutex};
    return g_controller.Drop();
}

void Reset() {
    std::scoped_lock lock{g_mutex};
    g_pending_start = false; // AzaharFrame fixd: the setting's change wins over the remembered level
    ResetLocked("reset to the setting: Internal Resolution changed"); // AzaharFrame fixd: was "from the factor itself again"
    g_controller.HoldSymptoms(); // AzaharFrame bfidr: the new factor's own burst
}

void SetGameLevel(int factor) { // AzaharVR: Optimize
    std::scoped_lock lock{g_mutex};
    const uint64_t title = Title();
    if (title == 0) {
        return;
    }
    LoadLevels();
    bool changed = false;
    for (auto it = g_levels.begin(); it != g_levels.end();) {
        if (it->first.first == title) {
            it = g_levels.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (factor > 0) {
        g_levels[{title, LevelModeNow()}] = factor;
        changed = true;
    }
    if (changed && Store().save) {
        Store().save({g_levels.begin(), g_levels.end()});
    }
}

void SetEnabled(bool on) {
    std::scoped_lock lock{g_mutex};
    if (g_installed) {
        VideoCore::DynamicResolution::g_on.store(on); // AzaharFrame frameblack
    }
    if (on == g_was_on) {
        return;
    }
    g_was_on = on;
    if (on) {
        TurnOn();
    } else {
        TurnOff();
    }
}

} // namespace FrameXr::DynamicResolution
