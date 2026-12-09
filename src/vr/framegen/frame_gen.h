// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// Lossless Scaling Frame Generation (LSFG) runner for AzaharVR's projection screen pass.
//
// PSXR frame gen: Azahar VR's FrameGen (src/frame_xr/vis/frame_gen.{h,cpp}, fix/super-res-stabilise
// 3bb6fc016) on PSXR's shared VR host, on plain Vulkan. Kept from Azahar: the GPU check, the DLL
// probe every 2 s (at once after Import Lossless.dll), a chain per eye (one mirrored for a mono
// picture), the 45-frame wait before a rebuild for a new size, the pacer, the state for the menu,
// the live rate. Changed for PSXR's presentation (one swapchain image drawn on the core's thread,
// released at the pacing gate): Azahar runs every XR refresh and picks a slot by time; PSXR runs
// once per new game picture and hands back every frame to show, the generated ones first and the
// real one last, each with the time it may be released at (the release thread holds it until
// then, then the pacing gate). The pacer's decision (how many frames to make) is taken once for
// both eyes, so both eyes always get the same interpolation. The picture is copied into the chain
// with a draw (any sampled image works, not only one with TRANSFER_SRC).

#pragma once

#include <cstdint>
#include <memory>

#include "vr/core_frame.h"
#include "vr/framegen/frame_gen_logic.h"
#include "vr/queue_lock.h"

namespace PSXR::VR::FrameGen {

/// At most 3 generated frames and the real one.
inline constexpr int kMaxOutputs = kFrameGenMaxGenerations + 1;

struct Output {
    CoreFrame frame;
    int64_t not_before_ns = 0; ///< steady_clock; 0: at once
};

class FrameGen {
public:
    FrameGen();
    ~FrameGen();

    FrameGen(const FrameGen&) = delete;
    FrameGen& operator=(const FrameGen&) = delete;

    void Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock);

    /// The core's thread, once per frame the screen shows (after Super Resolution and the
    /// Shader). 0: Frame Generation is off or can't run: show `in` as it is. Else `out[0..n-1]`
    /// is what to show in order (the last is the real picture; `in`'s semaphores are waited on by
    /// this pass or handed on in `out`). `unique_hz` is how many different pictures a second the
    /// headset can show (the pacing gate's rate); `now_ns` steady_clock.
    int Process(const CoreFrame& in, int64_t now_ns, uint32_t mode, uint32_t flow_pct,
                float unique_hz, Output out[kMaxOutputs]);

    /// Waits for the last Process's GPU work.
    void Idle();
    /// The game stops: the chains go (their history is of this game).
    void Reset();
    /// The chains go (their history is of the game before) and every resource with them.
    void Destroy();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace PSXR::VR::FrameGen
