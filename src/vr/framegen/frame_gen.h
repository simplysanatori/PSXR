// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// Lossless Scaling Frame Generation (LSFG) runner for AzaharVR's projection screen pass.
//
// PSXR frame gen: Azahar VR's FrameGen (src/frame_xr/vis/frame_gen.{h,cpp}, fix/super-res-stabilise
// 3bb6fc016) on PSXR's shared VR host, on plain Vulkan, run as Azahar runs it: on the XR thread,
// every refresh (Refresh = Azahar's Process). A new game picture is turned into the chain's next
// frame and the generated ones (Azahar's pacer: 2x / 3x, or targets 60 / 90 / 120 capped at the
// headset's rate, with its bypass); each refresh then shows the slot its time picks (Azahar's
// PickSlot): a generated frame or the real one. Kept from Azahar: the GPU check, the DLL probe
// every 2 s (at once after Import Lossless.dll), a chain per eye (one, mirrored, for a mono
// picture), the 45-frame settle before a rebuild, the rate counter and the states.
//
// PSXR's part: the XR thread can't read the core's images (they are the core's, and its next frame
// draws into them), so the core's thread copies each picture it shows into a ring of the runner's
// own images (Stage, after the screen pass took it); Refresh takes the newest. The screen the XR
// thread then shows is the runner's own swapchain, drawn each refresh (vr/framegen/
// session_frame_gen.cpp). One pacer for both eyes: both always show the same slot.

#pragma once

#include <cstdint>
#include <memory>

#include "vr/core_frame.h"
#include "vr/framegen/frame_gen_logic.h"
#include "vr/queue_lock.h"

namespace PSXR::VR::FrameGen {

/// What a refresh shows: an image per eye (the right one the left's for a mono picture), valid
/// until the next Refresh.
struct Shown {
    VkImage image[2] = {};
    VkImageView view[2] = {};
    VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; ///< a staged picture: TRANSFER_SRC
    uint32_t width = 0, height = 0;
    bool stereo = false;
    float aspect = 4.0f / 3.0f;
    uint32_t scale = 1;
    bool generated = false; ///< a generated frame (not the game's own)
};

class FrameGen {
public:
    FrameGen();
    ~FrameGen();

    FrameGen(const FrameGen&) = delete;
    FrameGen& operator=(const FrameGen&) = delete;

    void Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock);

    /// The core's thread, for each frame the screen shows, after the screen pass's submit (its
    /// semaphores are waited on there, so this submit comes after them in the queue): the eyes'
    /// pictures into the ring for Refresh. Does nothing while `mode` is Off.
    void Stage(const CoreFrame& in, uint32_t mode);

    /// The XR thread, every refresh (Azahar's Process): runs LSFG on a new staged picture and
    /// picks the slot to show by `now_ns` (steady_clock). False: nothing to show this way (Off,
    /// no DLL, an unsupported GPU, nothing staged yet): show the screen as usual. `display_hz`:
    /// the headset's refresh rate (Azahar caps the output at it).
    bool Refresh(int64_t now_ns, uint32_t mode, uint32_t flow_pct, float display_hz, Shown* out);

    /// The game stops: the chains and the staged pictures go (they are of this game).
    void Reset();
    /// Every resource goes.
    void Destroy();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace PSXR::VR::FrameGen
