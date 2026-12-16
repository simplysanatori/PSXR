// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/stats_source.h"

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include "frame_xr/vis/frame_gen_logic.h"
#include "frame_xr/vis/stats_rows.h"
#include "frame_xr/vis/thermal_stats.h"

namespace PSXR::VR::SharedMenu {

namespace {

namespace Vis = FrameXr::Vis;

// Azahar's (visuals.cpp): system-wide CPU use since the last call, from /proc/stat (0..100), or -1.
struct CpuSampler {
    uint64_t busy = 0, total = 0;
    float Sample() {
        std::ifstream f("/proc/stat");
        std::string cpu;
        uint64_t v[8]{};
        if (!(f >> cpu) || cpu != "cpu") {
            return -1.0f;
        }
        for (auto& x : v) {
            f >> x;
        }
        const uint64_t t = v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6] + v[7];
        const uint64_t b = t - v[3] - v[4]; // without idle and iowait
        const uint64_t dt = t - total, db = b - busy;
        const bool first = total == 0;
        total = t;
        busy = b;
        return first || dt == 0 ? -1.0f : 100.0f * static_cast<float>(db) / static_cast<float>(dt);
    }
};

// Azahar's: the GPU's clock (devfreq), in MHz, or -1.
int GpuClockMhz() {
    static const std::string path = [] {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator("/sys/class/devfreq", ec)) {
            if (e.path().filename().string().find("gpu") != std::string::npos) {
                return (e.path() / "cur_freq").string();
            }
        }
        return std::string{};
    }();
    if (path.empty()) {
        return -1;
    }
    std::ifstream f(path);
    uint64_t hz = 0;
    return f >> hz ? static_cast<int>(hz / 1'000'000) : -1;
}

// Azahar's: sysfs GPU use % (Adreno KGSL on Quest/Android), or -1.
float GpuBusySysfsPct() {
    std::ifstream f("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage");
    float pct = -1.0f;
    if (f >> pct && pct >= 0.0f && pct <= 100.0f) {
        return pct;
    }
    return -1.0f;
}

// Azahar's: the sysfs reads on their own thread, every 1.5 s, so no frame waits on them.
class SysStatsPoller {
public:
    struct Snapshot {
        Vis::ThermalReading thermal{};
        int gpu_clock_mhz = -1;
        float gpu_busy_sysfs_pct = -1.0f;
    };

    ~SysStatsPoller() {
        {
            std::scoped_lock lock{mutex};
            if (!started) {
                return;
            }
            stopping = true;
        }
        cv.notify_all();
        if (worker.joinable()) {
            worker.join();
        }
    }

    Snapshot Sample() {
        if (!started) {
            started = true;
            worker = std::thread([this] { Run(); });
        }
        std::scoped_lock lock{mutex};
        return latest;
    }

private:
    void Run() {
        Vis::ThermalSampler thermal;
        for (;;) {
            Snapshot next;
            next.thermal = thermal.Sample();
            next.gpu_clock_mhz = GpuClockMhz();
            next.gpu_busy_sysfs_pct = GpuBusySysfsPct();
            std::unique_lock lock{mutex};
            latest = next;
            if (cv.wait_for(lock, std::chrono::milliseconds(1500), [this] { return stopping; })) {
                return;
            }
        }
    }

    std::mutex mutex;
    std::condition_variable cv;
    Snapshot latest{};
    std::thread worker;
    bool started = false;
    bool stopping = false;
};

} // namespace

struct StatsSource::Impl {
    CpuSampler cpu;
    SysStatsPoller sys;
    std::vector<Vis::StatsRow> last; // PSXR next-visuals: LastRows
};

StatsSource::StatsSource() : impl(std::make_unique<Impl>()) {}
StatsSource::~StatsSource() = default;

StatsGroups StatsSource::Rows(const StatsNumbers& n) {
    // Azahar's Visuals::Impl::StatsRows, PSXR's numbers in.
    Vis::StatsInput in;
    in.game_fps = n.game.fps;
    in.emulation_speed = n.game.speed;
    in.frame_ms = n.game.frame_ms;
    in.frame_peak_ms = n.game.frame_peak_ms;
    in.slow_frames = n.game.slow_frames;
    in.display_hz = n.display_hz;
    in.late_frames = n.late_frames;
    in.factor = n.factor;
    in.dynamic = false; // PSXR has no Dynamic Resolution yet
    in.super_res = n.super_res;
    in.meta_super_res = 0; // no Meta Super Resolution row in PSXR
    in.frame_gen_mode = n.frame_gen_mode;
    in.frame_gen_state = static_cast<Vis::FrameGenState>(n.frame_gen_state);
    in.frame_gen_fps = {n.frame_gen_generated_fps, n.frame_gen_total_fps};
    in.cpu_pct = impl->cpu.Sample();
    const SysStatsPoller::Snapshot sys = impl->sys.Sample();
    in.gpu_pct = n.gpu_busy_pct >= 0.0f ? n.gpu_busy_pct : sys.gpu_busy_sysfs_pct; // Azahar's visuals.cpp
    in.gpu_mhz = sys.gpu_clock_mhz;
    in.heat = sys.thermal;
    in.limit = Vis::ClassifyLimitingFactor(Vis::BottleneckInput{
        .cpu_pct = in.cpu_pct,
        .gpu_pct = in.gpu_pct,
        .thermal = in.heat,
        .emulation_speed = in.emulation_speed,
        .game_fps = in.game_fps,
        .slow_frames = in.slow_frames,
        .late_frames = in.late_frames,
    });
    impl->last = Vis::BuildStatsRows(in);
    // PSXR next-visuals: no whole second of the game measured yet: its five rows say "-", not 0.
    if (!n.game.valid) {
        for (Vis::StatsRow& row : impl->last) {
            if (row.group == Vis::StatsGroup::Game) {
                row.value = "-";
            }
        }
    }
    StatsGroups groups;
    int last = -1;
    for (const Vis::StatsRow& row : impl->last) {
        if (static_cast<int>(row.group) != last) {
            groups.emplace_back();
            last = static_cast<int>(row.group);
        }
        groups.back().emplace_back(row.label, row.value);
    }
    return groups;
}

const std::vector<Vis::StatsRow>& StatsSource::LastRows() const {
    return impl->last;
}

std::string StatsLine(const StatsGroups& groups) {
    std::string line;
    for (const auto& g : groups) {
        for (const auto& [label, value] : g) {
            line += (line.empty() ? "" : "|") + label + "=" + value;
        }
    }
    return line;
}

} // namespace PSXR::VR::SharedMenu
