// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// AzaharFrame menuux: Dynamic Resolution's hand-off. The frame_xr thread decides how many steps
// under the internal resolution the renderer draws (frame_xr/dynamic_resolution.h); the renderer
// applies it where it reads the factor (RendererBase::GetResolutionScaleFactor) and says what
// the factor was before it. The rasterizer cache sees the new factor at its next frame and starts
// again at it, as it does for the setting itself. Header only: video_core does not link
// frame_xr. Zero steps (the default, and always without VR) changes nothing.

#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>

#include "common/common_types.h"

namespace VideoCore::DynamicResolution {

/// Steps under the factor (frame_xr's thread writes, the renderer reads).
inline std::atomic<u32> g_drop{0};
/// The factor before the steps, as the renderer last worked it out (0: not yet).
inline std::atomic<u32> g_base{0};

/// AzaharFrame hangwatch: the most a test lets the factor be (AZAHARFRAME_TEST_FACTOR_CAPS, or the
/// hang guard after a stall); 0: no cap.
inline std::atomic<u32> g_test_factor{0};

/// AzaharVR: the factor Apply last gave, the one the game is drawn at (0: none yet). The stats
/// panel's Resolution row reads it.
inline std::atomic<u32> g_drawn{0};

/// The factor to draw at for `base`, at least 1.
inline u32 Apply(u32 base) {
    g_base.store(base, std::memory_order_relaxed);
    const u32 drop = g_drop.load(std::memory_order_relaxed);
    const u32 factor = base > drop ? base - drop : 1;
    const u32 cap = g_test_factor.load(std::memory_order_relaxed);
    const u32 drawn = cap > 0 ? std::max(1u, std::min(factor, cap)) : factor;
    g_drawn.store(drawn, std::memory_order_relaxed);
    return drawn;
}

/// The factor another console's game may be drawn at, for Internal Resolution `setting` (0: Auto,
/// which is `automatic` now): with Dynamic Resolution `on`, two steps over the setting, which then
/// is its floor, as the 3DS's immersive modes draw (vr_immersive.h). 1x stays 1x.
constexpr u32 AltBase(u32 setting, u32 automatic, bool on) {
#ifdef AZAHARVR_QUEST
    constexpr u32 kSteps = 0;
#else
    constexpr u32 kSteps = 2;
#endif
    constexpr u32 kMaxScale = 8;
    if (setting == 0) {
        return std::max(automatic, 1u);
    }
    return on && setting > 1 ? std::max(setting, std::min(setting + kSteps, kMaxScale)) : setting;
}

// How far behind the GPU is: the XR target notes when a frame's last work went to the queue
// (NoteSubmit, after the flush in RenderToXr) and when its fence signalled (NoteGpuDone, on the
// handoff thread that waits for it). A GPU that keeps up finishes that last bit in a few ms; one
// that cannot is still on earlier work and takes about a game frame or more.
inline std::atomic<s64> g_submit_ns{0};
inline std::atomic<u32> g_gpu_frames{0};
inline std::atomic<u64> g_gpu_us_sum{0};
inline std::atomic<u32> g_gpu_us_max{0};

inline s64 NowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

inline void NoteSubmit() {
    g_submit_ns.store(NowNs(), std::memory_order_relaxed);
}

inline void NoteGpuDone() {
    const s64 at = g_submit_ns.exchange(0, std::memory_order_relaxed);
    if (at == 0) {
        return;
    }
    const s64 us = (NowNs() - at) / 1000;
    if (us < 0 || us > 1'000'000) {
        return;
    }
    g_gpu_frames.fetch_add(1, std::memory_order_relaxed);
    g_gpu_us_sum.fetch_add(static_cast<u64>(us), std::memory_order_relaxed);
    u32 prev = g_gpu_us_max.load(std::memory_order_relaxed);
    while (static_cast<u32>(us) > prev &&
           !g_gpu_us_max.compare_exchange_weak(prev, static_cast<u32>(us))) {
    }
}

struct GpuSecond {
    u32 frames = 0;
    double avg_ms = 0.0;
    double max_ms = 0.0;
};

/// The frames noted since the last call (the frame_xr thread, once a second).
inline GpuSecond TakeGpuSecond() {
    GpuSecond g;
    g.frames = g_gpu_frames.exchange(0, std::memory_order_relaxed);
    const u64 sum = g_gpu_us_sum.exchange(0, std::memory_order_relaxed);
    g.max_ms = g_gpu_us_max.exchange(0, std::memory_order_relaxed) / 1000.0;
    g.avg_ms = g.frames ? static_cast<double>(sum) / 1000.0 / g.frames : 0.0;
    return g;
}

// AzaharFrame frameblack: the emulator's GPU busy timer (renderer_vulkan/vk_gpu_busy.h) for
// Dynamic Resolution's rule with the screens as quads (frame_xr/dynamic_resolution.h XrRules). The
// owner: on the standalone headsets it runs while Dynamic Resolution is on; off, as before, only
// with AZAHARFRAME_GPU_BUSY=1. The switch wins: =0 off, =1 on (any other value: off, as before).
// The Frame and PC: only the switch, as before. Live: frame_xr writes g_on each second (and at
// VR's start and stop, and a toggle), the renderer reads it at each command buffer.
inline std::atomic<bool> g_on{false}; ///< Dynamic Resolution on, in VR (frame_xr writes)
/// AzaharVR: Optimize is measuring (frame_xr/optimize_probe.h): the timer runs for it too, unless
/// the switch turned it off.
inline std::atomic<bool> g_probe{false};
enum class GpuBusySwitch { Unset, Off, On };
constexpr GpuBusySwitch GpuBusySwitchFrom(const char* env) {
    if (env == nullptr) {
        return GpuBusySwitch::Unset;
    }
    return env[0] == '1' && env[1] == '\0' ? GpuBusySwitch::On : GpuBusySwitch::Off;
}
#ifdef AZAHARVR_QUEST
inline constexpr bool kGpuBusyWithDynamic = true;
#else
inline constexpr bool kGpuBusyWithDynamic = false;
#endif
/// Whether the timer may ever run (its query pool is made).
constexpr bool GpuBusyMayRun(GpuBusySwitch sw, bool with_dynamic = kGpuBusyWithDynamic) {
    return sw == GpuBusySwitch::On || (sw == GpuBusySwitch::Unset && with_dynamic);
}
/// Whether it runs now, with Dynamic Resolution `dynamic_on`.
constexpr bool GpuBusyRuns(GpuBusySwitch sw, bool dynamic_on,
                           bool with_dynamic = kGpuBusyWithDynamic) {
    return sw == GpuBusySwitch::On || (sw == GpuBusySwitch::Unset && with_dynamic && dynamic_on);
}

} // namespace VideoCore::DynamicResolution
