// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR host3d: Azahar VR's Mailbox (src/video_core/vr_immersive.h, fix/super-res-stabilise
// db2951904), cut down to what a libretro core is handed: each eye's pose and field of view as
// the XR thread located them (xrLocateViews in LOCAL), and how many times the screen was
// recentred. One writer (the XR thread), any number of readers (the core's thread answering
// GET_VR_FRAME_STATE). A reader never blocks the writer; a read that overlaps a write is retried
// a few times and otherwise skipped (the core gets the one before).

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "vr/core_frame.h"

namespace PSXR::VR {

struct HeadViews {
    CoreFrame::EyeView eye[2];
    uint32_t recentres = 0; ///< counts Reset Position: a change is RETRO_VR_FRAME_RECENTERED
};

class ViewMailbox {
public:
    void Publish(const HeadViews& v) noexcept {
        const uint32_t s = seq.load(std::memory_order_relaxed);
        seq.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (std::size_t e = 0; e < 2; e++) {
            for (std::size_t i = 0; i < 3; i++) {
                values[e * kPerEye + i].store(v.eye[e].position[i], std::memory_order_relaxed);
            }
            for (std::size_t i = 0; i < 4; i++) {
                values[e * kPerEye + 3 + i].store(v.eye[e].orientation[i],
                                                  std::memory_order_relaxed);
                values[e * kPerEye + 7 + i].store(v.eye[e].fov_tan[i], std::memory_order_relaxed);
            }
        }
        recentres.store(v.recentres, std::memory_order_relaxed);
        seq.store(s + 2, std::memory_order_release);
    }

    /// False: nothing published yet, or a write was in progress every try.
    bool Read(HeadViews& out) const noexcept {
        for (int attempt = 0; attempt < 4; attempt++) {
            const uint32_t s0 = seq.load(std::memory_order_acquire);
            if (s0 == 0) {
                return false;
            }
            if (s0 & 1) {
                continue;
            }
            HeadViews v;
            for (std::size_t e = 0; e < 2; e++) {
                for (std::size_t i = 0; i < 3; i++) {
                    v.eye[e].position[i] = values[e * kPerEye + i].load(std::memory_order_relaxed);
                }
                for (std::size_t i = 0; i < 4; i++) {
                    v.eye[e].orientation[i] =
                        values[e * kPerEye + 3 + i].load(std::memory_order_relaxed);
                    v.eye[e].fov_tan[i] = values[e * kPerEye + 7 + i].load(std::memory_order_relaxed);
                }
            }
            v.recentres = recentres.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq.load(std::memory_order_relaxed) == s0) {
                out = v;
                return true;
            }
        }
        return false;
    }

private:
    static constexpr std::size_t kPerEye = 11; ///< position 3, orientation 4, fov_tan 4
    std::atomic<uint32_t> seq{0};
    std::array<std::atomic<float>, 2 * kPerEye> values{};
    std::atomic<uint32_t> recentres{0};
};

} // namespace PSXR::VR
