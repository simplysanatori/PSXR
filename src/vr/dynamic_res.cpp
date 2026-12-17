// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/dynamic_res.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <mutex>

#include "common/file_util.h"
#include "common/settings.h"
#include "frame_xr/dynamic_resolution.h"
#include "video_core/vr_dynamic_resolution.h"
#include "vr/dynamic_resolution_link.h"
#include "vr/log.h"

namespace {

std::mutex g_game_mutex;
std::string g_game;
std::atomic<uint64_t> g_gpu_us_sum{0};
std::atomic<uint32_t> g_gpu_frames{0};
std::atomic<uint32_t> g_emu_frames{0};
std::atomic<uint64_t> g_pictures{0};
std::atomic<int64_t> g_last_frame_us{0}, g_max_gap_us{0};
std::atomic<int> g_setting{0}, g_ceiling{0}, g_drawn{0};
std::atomic<bool> g_on{false};
std::atomic<bool> g_stats{false};                 // PSXR next-scale: Show Stats
std::atomic<uint64_t> g_pass_us_sum{0};           // the XR pass's GPU time this second
std::atomic<uint32_t> g_pass_images{0};
std::atomic<float> g_busy_pct{-1.0f};             // Azahar's GPU stat, last second
double g_since_start = 0.0; // XR thread

// PSXR_DYNRES_TEST_LOAD=MS,FROM,TO (a test aid): from FROM to TO seconds after VR started, each
// timed second's game GPU time gains MS at the ceiling, scaled by the factor's pixels ((drawn /
// ceiling)^2), as a GPU too slow for the ceiling would take: the desktop's GPU never reaches the
// line with these consoles. A fourth number, GAME, stands for the game's own time at the ceiling
// instead of the measured one, scaled the same way: a desktop GPU clocks down under a light game, and
// its times then say nothing of the factor.
struct TestLoad {
    double ms = 0.0, from = 0.0, to = 0.0;
    double game = -1.0; ///< the game's own cost at the ceiling instead of the measured one (-1: measured)
};
TestLoad ReadTestLoad() {
    TestLoad t;
    if (const char* e = std::getenv("PSXR_DYNRES_TEST_LOAD")) {
        if (std::sscanf(e, "%lf,%lf,%lf,%lf", &t.ms, &t.from, &t.to, &t.game) < 3) {
            t = {};
        }
    }
    return t;
}

// What Azahar's controller decided, to the stereo screen.
void Mirror() {
    PSXR::VR::DynamicResolution::SetDrop(static_cast<int>(
        VideoCore::DynamicResolution::g_drop.load(std::memory_order_relaxed)));
}

} // namespace

// Azahar's frame_xr.h: the game the remembered levels are kept for (0: none). PSXR: FNV-1a of the
// game's per-game key.
namespace FrameXr {
uint64_t GameTitleId() {
    std::scoped_lock lock{g_game_mutex};
    if (g_game.empty()) {
        return 0;
    }
    uint64_t h = 1469598103934665603ull;
    for (const unsigned char c : g_game) {
        h = (h ^ c) * 1099511628211ull;
    }
    return h | 1;
}
} // namespace FrameXr

namespace PSXR::VR::DynamicRes {

namespace DR = FrameXr::DynamicResolution;

void Start(const std::string& user_dir) {
    g_since_start = 0.0;
    FileUtil::g_user_dir = user_dir;
    if (user_dir.empty()) { // no folder: nothing remembered (Azahar's path would be the cwd's)
        DR::LevelStore none;
        none.load = [] { return DR::LevelList{}; };
        none.save = [](DR::LevelList) {};
        none.title = [] { return FrameXr::GameTitleId(); };
        DR::SetLevelStore(std::move(none));
    }
    Settings::values.vr_dynamic_resolution.SetValue(g_on.load());
    DR::Install();
    Mirror();
}

void Stop() {
    DR::Uninstall();
    Mirror();
}

void SetGame(const std::string& key) {
    {
        std::scoped_lock lock{g_game_mutex};
        if (g_game == key) {
            return;
        }
        g_game = key;
    }
    DR::Reset(); // Azahar's SetGameRunning: each game starts from the factor, nothing learnt
    Mirror();
}

void NoteFactor(bool on, int setting, int ceiling, int drawn) {
    // A new ceiling or floor (Immersive on or off, another Internal Resolution): Azahar's Reset,
    // as its menu does for a new Internal Resolution: from the factor itself, nothing learnt of
    // the seconds before (they were judged against another ceiling).
    const int was_setting = g_setting.exchange(setting, std::memory_order_relaxed);
    const int was_ceiling = g_ceiling.exchange(ceiling, std::memory_order_relaxed);
    if ((was_setting != setting || was_ceiling != ceiling) && was_ceiling != 0) {
        DR::Reset();
        Mirror();
    }
    g_on.store(on, std::memory_order_relaxed);
    g_drawn.store(drawn, std::memory_order_relaxed);
    Settings::values.vr_dynamic_resolution.SetValue(on);
    // The floor is 1x (owner, 2026-12-17: Dragon Quest VIII at 4x took 53 ms a picture on the Frame
    // and nothing came off, the floor being the setting). Azahar's controller takes 0 (its Auto)
    // for a 1x floor; the setting is only its floor there.
    Settings::RunningGraphics().resolution_factor.SetValue(0u);
    // Azahar's renderer side (VideoCore::DynamicResolution::Apply): the ceiling the controller
    // steps under, and the factor drawn.
    VideoCore::DynamicResolution::g_base.store(static_cast<uint32_t>(std::max(ceiling, 1)),
                                               std::memory_order_relaxed);
    VideoCore::DynamicResolution::g_drawn.store(static_cast<uint32_t>(std::max(drawn, 0)),
                                                std::memory_order_relaxed);
}

bool Timing() {
    return g_on.load(std::memory_order_relaxed) || g_stats.load(std::memory_order_relaxed);
}

void NoteStatsShown(bool on) {
    if (g_stats.exchange(on, std::memory_order_relaxed) != on) {
        VR_LOG_INFO("dynres: Show Stats %s: the game's GPU time is %s", on ? "on" : "off",
                    on || g_on.load(std::memory_order_relaxed) ? "timed" : "not timed");
    }
}

void NotePassGpu(double ms) {
    if (!(ms >= 0.0) || ms > 1000.0) {
        return;
    }
    g_pass_us_sum.fetch_add(static_cast<uint64_t>(std::llround(ms * 1000.0)), std::memory_order_relaxed);
    g_pass_images.fetch_add(1, std::memory_order_relaxed);
}

float GpuBusyPct() {
    return g_busy_pct.load(std::memory_order_relaxed);
}

void NoteGameFrame(bool new_picture) {
    // The longest gap between two game frames this second (a step's hitch, in the log line).
    const int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    const int64_t last = g_last_frame_us.exchange(now, std::memory_order_relaxed);
    if (last > 0) {
        const int64_t gap = now - last;
        int64_t max = g_max_gap_us.load(std::memory_order_relaxed);
        while (gap > max && !g_max_gap_us.compare_exchange_weak(max, gap, std::memory_order_relaxed)) {
        }
    }
    g_emu_frames.fetch_add(1, std::memory_order_relaxed);
    if (new_picture) {
        g_pictures.fetch_add(1, std::memory_order_relaxed);
    }
}

uint64_t GameFrames() {
    return g_pictures.load(std::memory_order_relaxed);
}

void NoteGameGpu(double ms) {
    if (!(ms >= 0.0) || ms > 1000.0) {
        return;
    }
    g_gpu_us_sum.fetch_add(static_cast<uint64_t>(std::llround(ms * 1000.0)), std::memory_order_relaxed);
    g_gpu_frames.fetch_add(1, std::memory_order_relaxed);
}

void NoteSecond(double seconds, uint32_t display_frames, double period_ms, bool live) {
    static const TestLoad test = ReadTestLoad();
    g_since_start += seconds;
    DR::Second s;
    s.seconds = seconds;
    s.display_frames = display_frames;
    s.period_ms = period_ms;
    s.emu_frames = g_emu_frames.exchange(0, std::memory_order_relaxed);
    s.gpu_frames = g_gpu_frames.exchange(0, std::memory_order_relaxed);
    const uint64_t us = g_gpu_us_sum.exchange(0, std::memory_order_relaxed);
    s.gpu_ms = s.gpu_frames ? static_cast<double>(us) / 1000.0 / s.gpu_frames : 0.0;
    const double measured = s.gpu_ms;
    {
        // PSXR next-scale: Azahar's GPU stat (frame_xr/app.cpp, "GPU busy"): the game's timed GPU
        // work and the XR pass's a refresh, against the refresh period.
        const uint64_t pass_us = g_pass_us_sum.exchange(0, std::memory_order_relaxed);
        const uint32_t pass_n = g_pass_images.exchange(0, std::memory_order_relaxed);
        float pct = -1.0f;
        if (display_frames > 0 && (s.gpu_frames > 0 || pass_n > 0) && period_ms > 0.0) {
            const double per = 1000.0 * static_cast<double>(display_frames);
            const double busy = 100.0 * (static_cast<double>(us) + static_cast<double>(pass_us)) / per / period_ms;
            pct = static_cast<float>(std::clamp(busy, 0.0, 100.0));
        }
        g_busy_pct.store(pct, std::memory_order_relaxed);
    }
    const double gap_ms = static_cast<double>(g_max_gap_us.exchange(0, std::memory_order_relaxed)) / 1000.0;
    const int ceiling = g_ceiling.load(), drawn = g_drawn.load();
    if (test.game >= 0.0 && s.gpu_frames > 0 && ceiling > 0 && drawn > 0) {
        const double share = static_cast<double>(drawn) / ceiling;
        s.gpu_ms = test.game * share * share;
    }
    const bool loaded = test.ms > 0.0 && g_since_start >= test.from && g_since_start < test.to &&
                        s.gpu_frames > 0 && ceiling > 0 && drawn > 0;
    if (loaded) {
        const double share = static_cast<double>(drawn) / ceiling;
        s.gpu_ms += test.ms * share * share;
    }
    s.live = live;
    s.factor = drawn;
    DR::NoteSecond(s);
    Mirror();
    if (g_on.load(std::memory_order_relaxed) && live) {
        VR_LOG_INFO("dynres: %.1fs: game GPU %.2f ms a picture (%u pictures, %u frames, longest gap "
                    "%.1f ms)%s, period %.2f ms, %u display frames; Internal Resolution %dx, ceiling "
                    "%dx, drawn %dx, %d steps under it",
                    g_since_start, measured, s.gpu_frames, s.emu_frames, gap_ms,
                    loaded ? (", with the test load " + std::to_string(s.gpu_ms) + " ms").c_str() : "",
                    period_ms, display_frames, g_setting.load(), ceiling, drawn, DR::Drop());
    }
}

} // namespace PSXR::VR::DynamicRes
