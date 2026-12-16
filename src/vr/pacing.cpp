// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: copied from Azahar VR src/frame_xr/pacing.cpp (b10dbbfca); see pacing.h.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <cstdio>
#include "vr/log.h"
#include "vr/pacing.h"
#include "vr/platform.h"

namespace PSXR::VR {

namespace {

namespace P = XrPacer;

int64_t NowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool SwitchOn(const char* name) {
    const char* v = std::getenv(name);
    return !v || !*v || v[0] != '0';
}

// AzaharFrame cheaprender: live (frame_xr/test_switches.h), on with "1".
constexpr const char* kRealignSwitch = "PSXR_XR_PACE_REALIGN";
bool RealignOn() {
    const char* v = std::getenv(kRealignSwitch); // PSXR: the environment, not a live switch
    return v && v[0] == '1';
}

// PSXR: in place of Azahar's fmt formatting, for the few texts built in pieces.
template <typename... Args>
std::string Format(const char* format, Args... args) {
    char text[512];
    std::snprintf(text, sizeof(text), format, args...);
    return text;
}

} // namespace

void Pacing::Configure(bool set_release_) {
    set_release = set_release_;
    gate_switch = SwitchOn("PSXR_XR_PACE_GATE");
    const char* t = std::getenv("PSXR_XR_PACE_TRACE"); // =1: a log line per frame
    trace = t && t[0] == '1';
    pictures_switch = SwitchOn("PSXR_XR_PACE_PICTURES"); // pacing2 (0: by release)
    const bool lock = SwitchOn("PSXR_XR_PACE_LOCK");
    P::Get().lock_switch.store(lock);
    {
        std::scoped_lock guard{mutex};
        realign_switch = RealignOn();
        realigner.Reset();
    }
    VR_LOG_INFO("xr: pacing (its gate and lock at 120 Hz only; the rate is read each frame): gate %s (%s%s), lock %s (PSXR_XR_PACE_GATE, "
                "PSXR_XR_PACE_PICTURES, PSXR_XR_PACE_LOCK, %s)",
                !gate_switch   ? "off"
                : !set_release ? "off (needs set releases)"
                               : "on",
                pictures_switch ? "by game picture" : "by release",
                RealignOn() ? ", realigned after a late picture" : "", lock ? "on" : "off",
                kRealignSwitch);
}

void Pacing::NoteLatchTime() {
    latch_lock_ns.store(NowNs(), std::memory_order_relaxed);
}

void Pacing::NoteLatch(uint64_t shown_serial, int64_t period, bool shown_now) {
    const int64_t latch = latch_lock_ns.load(std::memory_order_relaxed);
    {
        std::scoped_lock lock{mutex};
        gate.Latch(shown_now ? shown_serial : 0, PictureOf(shown_serial));
        if (trace) {
            VR_LOG_INFO("xr: pacing trace: latch at %.2f ms: frame %llu (%u ended frames), "
                        "picture %llu (%u ended frames)",
                        (latch % 1'000'000'000) / 1e6, static_cast<unsigned long long>(gate.shown),
                        static_cast<unsigned>(gate.count),
                        static_cast<unsigned long long>(gate.shown_picture),
                        static_cast<unsigned>(gate.picture_count));
        }
        period_ns = period;
        last_latch_ns = latch;
        shown = shown_now;
    }
    cv.notify_all();
    auto& s = P::Get();
    s.period_ns.store(period, std::memory_order_relaxed);
    s.latch_ns.store(latch, std::memory_order_relaxed);
    s.session.store(shown_now, std::memory_order_relaxed);
}

bool Pacing::GateActive(int64_t now_ns) const {
    // AzaharVR: at 90 Hz 30 pictures a second are even (3 refreshes each), 60 are not.
    const bool even = P::EvenCadencePeriod(period_ns) ||
                      (Platform::kAndroid && pictures_switch &&
                       P::NinetyPeriod(period_ns) && cadence.Cadence() == 2);
    return gate_switch && set_release && !file_off && shown && even &&
           now_ns - last_latch_ns < 3 * period_ns;
}

uint64_t Pacing::PictureOf(uint64_t serial) const {
    if (serial == 0) {
        return 0;
    }
    const PictureEntry& e = pictures[serial % kPictureRing];
    return e.serial == serial ? e.picture : 0;
}

uint64_t Pacing::PictureSerial(uint64_t release_serial) const {
    if (release_serial == 0) {
        return 0;
    }
    std::scoped_lock lock{mutex};
    return PictureOf(release_serial);
}

uint32_t Pacing::Needed(uint64_t released, uint64_t released_picture, bool is_new,
                        uint32_t cadence_now, bool realign) const {
    if (pictures_switch) {
        return gate.PictureNeeded(released_picture, is_new, cadence_now, realign,
                                  P::NinetyPeriod(period_ns));
    }
    // By release (PSXR_XR_PACE_PICTURES=0, the gate before pacing2): every release waits
    // for two ended frames of the one before.
    if (gate.Open(released)) {
        return 0;
    }
    return released == gate.shown ? 2 - std::min<uint32_t>(gate.count, 2) : 2;
}

void Pacing::NoteEmuFrame(uint64_t game_swaps) {
    latest_game_swaps.store(game_swaps, std::memory_order_relaxed);
    if (!Platform::kAndroid) {
        return;
    }
    std::scoped_lock lock{mutex};
    cadence.Note(emu_frames++ != 0 && game_swaps != emu_swaps);
    emu_swaps = game_swaps;
}

void Pacing::WaitSlot(uint64_t released, uint64_t game_swaps) {
    latest_game_swaps.store(game_swaps, std::memory_order_relaxed);
    const int64_t now = NowNs();
    std::unique_lock lock{mutex};
    // AzaharFrame pacing2: a new game picture, or the one before again (no top screen swap since
    // the frame before: a game at 30 or 20 pictures a second, common/xr_pacer.h Gate).
    const bool first = !have_swaps;
    const bool swapped = !first && game_swaps != last_swaps;
    have_swaps = true;
    last_swaps = game_swaps;
    if (!Platform::kAndroid) {
        cadence.Note(swapped);
    } // else NoteEmuFrame
    const bool is_new = first || swapped || !cadence.Swapping() || picture_seq == 0;
    if (is_new) {
        picture_seq++;
        new_pictures++;
    } else {
        repeats++;
    }
    const uint64_t next = released + 1; // ReleaseFrame's serial for this one
    pictures[next % kPictureRing] = PictureEntry{next, picture_seq};
    const uint64_t released_picture = PictureOf(released);
    const uint32_t c = cadence.Cadence();
    cadence_sum += c;
    // AzaharFrame cheaprender: a new picture held 2 or more frames for the kRuns-th time in a row
    // goes after max(2, cadence) frames of the one on view (xr_pacer.h Realign; switch off: never).
    bool realign = false;
    if (is_new && pictures_switch && GateActive(now)) {
        realign = realigner.Note(realign_switch, Needed(released, released_picture, true, c), c);
        realigns += realign ? 1 : 0;
    }
    NotePhase(released, released_picture, is_new, c, now, realign);
    if (!GateActive(now)) {
        return;
    }
    const uint32_t needed = Needed(released, released_picture, is_new, c, realign);
    if (needed == 0) {
        return;
    }
    // At 60 pictures a second at most one period and 2 ms, as before; at 30 or 20 until the
    // picture on view has had its 4 or 6 frames (each latch notifies), and 2 ms.
    const int64_t hold_ns =
        (pictures_switch && c > 1 ? static_cast<int64_t>(needed) : 1) * period_ns + 2'000'000;
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::nanoseconds(hold_ns);
    const uint32_t count_before = gate.picture_count;
    const bool on_view = gate.shown_picture == released_picture;
    const bool open = cv.wait_until(lock, deadline, [&] {
        return Needed(released, released_picture, is_new, c, realign) == 0 ||
               !GateActive(NowNs());
    });
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    if (trace) {
        VR_LOG_INFO("xr: pacing trace: frame %llu held %.2f ms (picture %llu %s, %u ended "
                    "frames, cadence %u)",
                    static_cast<unsigned long long>(released), ms,
                    static_cast<unsigned long long>(released_picture),
                    on_view ? "on view" : "not yet on view", static_cast<unsigned>(count_before),
                    static_cast<unsigned>(c));
    }
    gate_waits++;
    gate_wait_max_ms = std::max(gate_wait_max_ms, ms);
    if (!open) {
        gate_timeouts++;
    } else if (Needed(released, released_picture, is_new, c, realign) == 0) {
        holds_prevented++;
    }
}

void Pacing::NotePhase(uint64_t released, uint64_t released_picture, bool is_new,
                       uint32_t cadence_now, int64_t ready, bool realign) {
    if (!shown || period_ns <= 0 || last_latch_ns == 0 || ready - last_latch_ns >= 3 * period_ns) {
        return; // no frame loop showing the game at a steady rate
    }
    const double period_us = period_ns / 1000.0;
    const double since_us = (ready - last_latch_ns) / 1000.0;
    if (trace) {
        VR_LOG_INFO("xr: pacing trace: ready at %.2f ms after frame %llu (picture %llu, %s): "
                    "%.2f ms after the last latch, %.2f ms after the limiter woke; %s (cadence %u)",
                    (ready % 1'000'000'000) / 1e6, static_cast<unsigned long long>(released),
                    static_cast<unsigned long long>(released_picture),
                    released_picture == gate.shown_picture ? "on view" : "not yet on view",
                    since_us / 1000.0, (ready - P::Get().wake_ns.load()) / 1e6,
                    is_new ? "new picture" : "the same picture again",
                    static_cast<unsigned>(cadence_now));
    }
    if (!is_new && pictures_switch) {
        return; // the same picture again: it never waits, and when it goes up does not matter
    }
    // Held by the gate: the game runs ahead of the cadence the gate keeps (SampleErrorUs). The
    // picture before goes up at the next latch (not on view yet) and may make way after 2 x
    // cadence.
    const bool gated = GateActive(ready);
    const uint32_t needed =
        gated ? Needed(released, released_picture, true, cadence_now, realign) : 0;
    const double error_us = P::SampleErrorUs(since_us, needed, period_us);
    auto& s = P::Get();
    s.phase_error_ns.store(static_cast<int64_t>(error_us * 1000.0), std::memory_order_relaxed);
    s.phase_gated.store(gated, std::memory_order_relaxed);
    s.phase_seq.fetch_add(1, std::memory_order_release);
    filter.Add(error_us, period_us); // for the log line (the lock keeps its own)
    mean_ms = filter.MeanUs() / 1000.0;
    if (to_latch_ms.size() < 1000) {
        const double to_latch = period_us / 2 - P::PhaseErrorUs(since_us, period_us);
        to_latch_ms.push_back(static_cast<float>(to_latch / 1000.0));
    }
}

void Pacing::Second(double seconds) {
    auto& s = P::Get();
    const bool off_file = false; // PSXR: no xr_pace_off file (no user folder in src/vr yet)
    s.file_off.store(off_file);
    const bool realign_now = RealignOn(); // AzaharFrame cheaprender (live)

    std::vector<float> phases;
    uint32_t runs[4];
    uint32_t picture_runs[6];
    uint32_t news, again;
    double cadence_avg;
    uint32_t waits, timeouts, prevented;
    double wait_max;
    bool gate_on, was_shown;
    uint32_t realigned = 0;
    bool realign_on = false;
    double mean, concentration;
    int64_t period;
    {
        std::scoped_lock lock{mutex};
        file_off = off_file;
        if (realign_now != realign_switch) {
            VR_LOG_INFO("xr: pacing: %s=%d: the gate %s after a late picture", kRealignSwitch,
                        realign_now ? 1 : 0, realign_now ? "realigns" : "no longer realigns");
            realign_switch = realign_now;
            realigner.Reset();
        }
        realigned = std::exchange(realigns, 0);
        phases.swap(to_latch_ms);
        gate.TakeRuns(runs);
        gate.TakePictureRuns(picture_runs);
        { // PSXR next-rows: Late Frames, the pictures on view longer than the display rate over
          // the picture rate allows (60 at 90 Hz: 1 or 2 frames; a 3rd is late)
            uint32_t frames = 0, pictures = 0;
            for (int i = 0; i < 6; i++) {
                frames += static_cast<uint32_t>(i + 1) * picture_runs[i];
                pictures += picture_runs[i];
            }
            const int allowed =
                pictures ? static_cast<int>(std::ceil(static_cast<double>(frames) / pictures - 0.05))
                         : 6;
            uint32_t late = 0;
            for (int i = std::max(allowed, 1); i < 6; i++) {
                late += picture_runs[i];
            }
            late_pictures.store(late, std::memory_order_relaxed);
        }
        news = std::exchange(new_pictures, 0);
        again = std::exchange(repeats, 0);
        cadence_avg = news + again ? static_cast<double>(std::exchange(cadence_sum, 0)) /
                                         (news + again)
                                   : 1.0;
        waits = std::exchange(gate_waits, 0);
        timeouts = std::exchange(gate_timeouts, 0);
        prevented = std::exchange(holds_prevented, 0);
        wait_max = std::exchange(gate_wait_max_ms, 0.0);
        gate_on = GateActive(NowNs());
        mean = mean_ms;
        concentration = filter.Concentration();
        was_shown = shown;
        period = period_ns;
        realign_on = realign_switch;
    }
    const uint32_t lock_frames = s.lock_frames.exchange(0);
    const int64_t corr_sum = s.correction_sum_us.exchange(0);
    const uint32_t corr_max = s.correction_max_us.exchange(0);
    const uint32_t no_sleep = s.no_sleep_frames.exchange(0);
    const uint32_t drops = s.audio_drops.exchange(0);
    const uint32_t dropped = s.audio_dropped_frames.exchange(0);
    if (!was_shown) {
        return; // no game on view: nothing to pace
    }
    const auto lock_off = static_cast<P::Off>(s.lock_off.load());
    const char* gate_why = !gate_switch                   ? "PSXR_XR_PACE_GATE=0"
                           : !set_release                 ? "no set releases"
                           : !P::EvenCadencePeriod(period) ? "not 120 Hz"
                                                          : "no session";
    const std::string mode =
        "gate " + (gate_on ? std::string("on") : Format("off (%s)", gate_why)) + ", lock " +
        (lock_off == P::Off::None ? std::string("on") : Format("off (%s)", P::OffText(lock_off)));
    std::string phase = "-";
    if (!phases.empty()) {
        std::sort(phases.begin(), phases.end());
        const auto at = [&](double q) {
            return phases[std::min(phases.size() - 1,
                                   static_cast<std::size_t>(q * (phases.size() - 1) + 0.5))];
        };
        phase = Format("%.1f/%.1f/%.1f/%.1f ms over %zu", at(0.05), at(0.5), at(0.95),
                       phases.back(), phases.size());
    }
    // AzaharFrame pacing2: by game picture (a repeat is the picture before again): a clean second
    // is all 2s at cadence 1, all 4s at cadence 2; releases on view as before.
    const std::string realigned_text =
        realign_on ? Format("; realigned %u times", realigned) : std::string{};
    VR_LOG_INFO(
        "xr: pacing %.1fs: %s at %.0f Hz; new picture ready to the next latch p5/p50/p95/max %s "
        "(smoothed %+.2f ms from the lock's target, concentration %.2f); game pictures %u and %u "
        "repeats (cadence %.1f): on view 1/2/3/4/5/6+ frames %u/%u/%u/%u/%u/%u; releases on view "
        "1/2/3/4+ frames %u/%u/%u/%u; gate waits %u (max %.1f ms, timeouts %u), 1-frame holds "
        "prevented %u; speed x%.5f, correction %+.0f us avg (max %u) over %u frames; limiter could "
        "not sleep %u frames; audio backlog drops %u (%u frames)%s",
        seconds, mode.c_str(), period > 0 ? 1e9 / period : 0.0, phase.c_str(),
        lock_off == P::Off::None ? s.phase_mean_ns.load() / 1e6 : mean, concentration, news, again,
        cadence_avg, picture_runs[0], picture_runs[1], picture_runs[2], picture_runs[3],
        picture_runs[4], picture_runs[5], runs[0], runs[1], runs[2], runs[3], waits, wait_max,
        timeouts, prevented, s.audio_ratio.load(),
        lock_frames ? static_cast<double>(corr_sum) / lock_frames : 0.0,
        static_cast<unsigned>(corr_max), lock_frames, no_sleep, drops, dropped,
        // AzaharFrame cheaprender: only while PSXR_XR_PACE_REALIGN is on
        realigned_text.c_str());
}

} // namespace PSXR::VR
