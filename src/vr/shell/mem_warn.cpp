// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-memory: Azahar VR's FrameMemWarn thread (citra_qt/frame_memwarn.cpp), its log lines
// in PSXR's log.

#include "vr/shell/mem_warn.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include "common/transient_memory.h"
#include "vr/log.h"

namespace PSXR::VR {

namespace MW = FrameXr::MemWatch;

std::atomic<bool> MemWarn::critical{false};

MemWarn::MemWarn(Callback callback_) : callback(std::move(callback_)) {
    dir = MW::ScopeDir();
    if (dir.empty()) {
        VR_LOG_INFO("memwarn: no memory limit (no scope): not watching");
        return;
    }
    const MW::Sample s = MW::Read(dir);
    VR_LOG_INFO("memwarn: watching every %d s, limit %llu MiB, high %llu MiB, now %llu MiB (warn "
                "at %d %%, pause at %d %%)",
                static_cast<int>(MW::kPeriodMs / 1000),
                static_cast<unsigned long long>(s.max >> 20),
                static_cast<unsigned long long>(s.high >> 20),
                static_cast<unsigned long long>(s.Used() >> 20), static_cast<int>(MW::kWarnAt * 100),
                static_cast<int>(MW::kPauseAt * 100));
    thread = std::thread([this] { Run(); });
}

MemWarn::~MemWarn() {
    {
        std::scoped_lock lock{mutex};
        quit = true;
    }
    cv.notify_all();
    if (thread.joinable()) {
        thread.join();
    }
    critical.store(false, std::memory_order_relaxed);
}

MW::Sample MemWarn::ReadNow() const {
    return dir.empty() ? MW::Sample{} : MW::Read(dir);
}

void MemWarn::Run() {
    using ull = unsigned long long;
    // Test driver: the ballast's steps, in seconds of the watch
    struct Step {
        double at_s;
        std::size_t mb;
        double share; ///< "SECONDS:87%": as much as brings the use to 87 % of the limit
    };
    std::vector<Step> steps;
    if (const char* env = std::getenv("PSXR_TEST_MEMWARN_BALLAST")) {
        std::string text = env;
        std::size_t pos = 0;
        while (pos < text.size()) {
            const std::size_t comma = text.find(',', pos);
            const std::string item = text.substr(pos, comma - pos);
            if (const std::size_t colon = item.find(':'); colon != std::string::npos) {
                const std::string v = item.substr(colon + 1);
                const bool pct = !v.empty() && v.back() == '%';
                steps.push_back({std::atof(item.substr(0, colon).c_str()),
                                 pct ? 0 : static_cast<std::size_t>(std::atol(v.c_str())),
                                 pct ? std::atof(v.c_str()) / 100.0 : 0.0});
            }
            pos = comma == std::string::npos ? text.size() : comma + 1;
        }
    }
    const auto start = std::chrono::steady_clock::now();
    MW::Watcher watcher;
    std::unique_lock lock{mutex};
    while (!quit) {
        const std::int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now() - start)
                                        .count();
        while (!steps.empty() && now_ms >= static_cast<std::int64_t>(steps.front().at_s * 1000)) {
            std::size_t mb = steps.front().mb;
            if (const double share = steps.front().share; share > 0.0) {
                const MW::Sample now = MW::Read(dir);
                const double want = share * static_cast<double>(now.max);
                mb = want > static_cast<double>(now.Used())
                         ? static_cast<std::size_t>((want - static_cast<double>(now.Used())) /
                                                    1048576.0)
                         : 0;
            }
            steps.erase(steps.begin());
            ballast.emplace_back(mb << 20, '\1'); // filled: every page is touched and counted
            VR_LOG_INFO("memwarn test: %zu MiB of ballast held", mb);
        }
        // Azahar's savemem: a save state's memory held for a moment is left out of the rules
        // (mem_watch.h). Read before and after the counters, the smaller: a save that let its
        // memory go meanwhile is not taken off memory no longer counted.
        const std::uint64_t transient_before = Common::TransientMemory::Bytes();
        const MW::Sample s = MW::Read(dir);
        const std::uint64_t transient =
            std::min(transient_before, Common::TransientMemory::Bytes());
        const bool held = Common::TransientMemory::Holds() > 0 || transient > 0;
        const MW::Action a = watcher.Step(s, now_ms, transient);
        if (watcher.Spared()) {
            VR_LOG_INFO("memwarn: a save state holds %llu MiB for a moment: not counted (%llu of "
                        "%llu MiB with it, %llu without)",
                        static_cast<ull>(transient >> 20), static_cast<ull>(s.Used() >> 20),
                        static_cast<ull>(s.max >> 20),
                        static_cast<ull>((s.Used() - std::min(transient, s.Used())) >> 20));
        }
        const bool was = critical.exchange(watcher.Critical(), std::memory_order_relaxed);
        if (was != watcher.Critical()) {
            VR_LOG_INFO("memwarn: %s (%llu of %llu MiB)",
                        watcher.Critical() ? "at the pause level: autosaves wait"
                                           : "under the pause level again",
                        static_cast<ull>(s.Used() >> 20), static_cast<ull>(s.max >> 20));
        }
        if (a != MW::Action::None) {
            VR_LOG_WARNING("memwarn: %s: %llu of %llu MiB (RAM %llu MiB less page cache %llu MiB, "
                           "swap %llu MiB, high events %llu)",
                           a == MW::Action::Warn ? "running low" : "almost out, pausing",
                           static_cast<ull>(s.Used() >> 20), static_cast<ull>(s.max >> 20),
                           static_cast<ull>(s.current >> 20), static_cast<ull>(s.cache >> 20),
                           static_cast<ull>(s.swap >> 20), static_cast<ull>(s.high_events));
            lock.unlock();
            callback(a, s.Used(), s.max);
            lock.lock();
        }
        // While a save holds memory, again soon: the sample right after it ends sees the memory
        // without it (and pauses then if that is still too much)
        cv.wait_for(lock,
                    std::chrono::milliseconds(held ? MW::kTransientPeriodMs : MW::kPeriodMs),
                    [this] { return quit; });
    }
}

} // namespace PSXR::VR
