// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: Azahar VR's QueueLock (src/frame_xr/session.h, b10dbbfca), moved to its own
// header. PSXR owns the mutex (Azahar borrowed the renderer's) and makes it recursive: a libretro
// core may hold it through lock_queue and then call the vkQueueSubmit the host wrapped, which
// takes it again (ARMSX2's VKLibretro does exactly that).

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>

namespace PSXR::VR {

/// Guards the one VkQueue the OpenXR session, the cores and the screen pass share (queue 0 of
/// the graphics family). Every vkQueueSubmit on it, and the OpenXR calls that may use it
/// (XR_KHR_vulkan_enable2: xrBeginFrame, xrEndFrame, swapchain create / acquire / release /
/// destroy), run under it.
/// How long each call waited for the lock is kept for the caller's thread (LastWaitUs) and,
/// on the XR thread (MarkXrThread), as a per-second maximum for its summary line.
class QueueLock {
public:
    template <typename F>
    auto With(F&& f) {
        const auto asked = std::chrono::steady_clock::now();
        std::scoped_lock queue_lock{mutex};
        NoteWait(asked);
        return f();
    }
    /// For callers that cannot use With (libretro's lock_queue / unlock_queue).
    void Lock() {
        const auto asked = std::chrono::steady_clock::now();
        mutex.lock();
        NoteWait(asked);
    }
    void Unlock() {
        mutex.unlock();
    }
    /// The wait of this thread's last With call, in microseconds.
    static uint64_t LastWaitUs() {
        return last_wait_us;
    }
    /// The frame loop's thread: its waits count for TakeMaxWaitUs.
    static void MarkXrThread() {
        xr_thread = true;
    }
    uint64_t TakeMaxWaitUs() {
        return max_wait_us.exchange(0, std::memory_order_relaxed);
    }

private:
    void NoteWait(std::chrono::steady_clock::time_point asked) {
        last_wait_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - asked)
                .count());
        if (!xr_thread) {
            return;
        }
        uint64_t prev = max_wait_us.load(std::memory_order_relaxed);
        while (last_wait_us > prev &&
               !max_wait_us.compare_exchange_weak(prev, last_wait_us, std::memory_order_relaxed)) {
        }
    }

    std::recursive_mutex mutex;
    std::atomic<uint64_t> max_wait_us{0};
    static inline thread_local uint64_t last_wait_us = 0;
    static inline thread_local bool xr_thread = false;
};

} // namespace PSXR::VR
