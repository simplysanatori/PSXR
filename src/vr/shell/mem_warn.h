// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-memory: Azahar VR's memory watch thread (citra_qt/frame_memwarn.{h,cpp}, FrameMemWarn),
// without its Qt dialog (pcsx2-qt/PSXR/PsxrMemWarn.cpp has that). The rules and the texts are
// Azahar's frame_xr/mem_watch.h (src/vr_shared); the launcher's scope (steam-frame/psxr.sh) gives
// the limit. PsxrMemWarn shows Level 1's toast and Level 2's question (VrShell::MemoryEvent in the
// headset) and pauses the game; the autosaves read Critical.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "frame_xr/mem_watch.h"

namespace PSXR::VR {

class MemWarn {
public:
    /// Called on the watch thread with Warn or Pause, PSXR's use and its limit (bytes).
    using Callback =
        std::function<void(FrameXr::MemWatch::Action, std::uint64_t used, std::uint64_t max)>;

    /// Starts watching when this process's cgroup has a memory limit (the launcher's scope); else
    /// does nothing at all.
    explicit MemWarn(Callback callback);
    ~MemWarn();
    MemWarn(const MemWarn&) = delete;
    MemWarn& operator=(const MemWarn&) = delete;

    [[nodiscard]] bool Active() const {
        return thread.joinable();
    }
    /// The counters now (the log after Turn Off Custom Textures).
    [[nodiscard]] FrameXr::MemWatch::Sample ReadNow() const;
    /// At Level 2 (MemWatch::Watcher::Critical): the autosaves wait. Any thread.
    static bool Critical() {
        return critical.load(std::memory_order_relaxed);
    }

private:
    void Run();

    std::string dir;
    Callback callback;
    std::mutex mutex;
    std::condition_variable cv;
    bool quit = false;
    std::thread thread;
    /// Test driver: PSXR_TEST_MEMWARN_BALLAST="SECONDS:MB,..." holds MB more memory from that
    /// second of the watch on (touched, so it counts), to reach the levels in a mock run;
    /// "SECONDS:87%" as much as brings the use to 87 % of the limit.
    std::vector<std::vector<char>> ballast;
    static std::atomic<bool> critical;
};

} // namespace PSXR::VR
