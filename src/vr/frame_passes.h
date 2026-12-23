// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR qt-cores: the passes a core's frame goes through before it is shown, in their order:
// Z-Buffer 3D (host3d: both eyes of a mono picture from its depth, eased in and out), then the
// screen passes, Super Resolution and the Shader (the game's own rows, else the global ones).
// Moved out of the headset's Runtime::SubmitFrame so the headset and pcsx2-qt's Flat presenter
// (vr/flat/flat_presenter.h) run the same passes in the same order on the shared device.

#pragma once

#include <chrono>
#include <mutex>
#include <string>

#include "vr/core_frame.h"
#include "vr/post/post_process.h"
#include "vr/post/super_res_pass.h"
#include "vr/queue_lock.h"
#include "vr/settings_store.h"
#include "vr/stereo/depth_shift_pass.h"

namespace PSXR::VR {

class FramePasses {
public:
    FramePasses() = default;
    FramePasses(const FramePasses&) = delete;
    FramePasses& operator=(const FramePasses&) = delete;

    /// The passes on the shared device. False only when Z-Buffer 3D has no pass (logged); the
    /// screen passes missing is no shader, not a failed start.
    bool Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock);
    void Shutdown();

    /// Z-Buffer 3D's settings (vr/stereo/stereo_screen.h sets them, any thread).
    void SetZBuffer(const ZBufferSettings& settings);

    /// Z-Buffer 3D: a mono frame with depth made into two eyes while on (the core's thread).
    /// `holo`: Window Parallax's move; `max_shift`: the widest the eyes may be apart (a share of
    /// the picture's width); `convergence_depth`: Eye-Tracked Convergence's (ZBufferSettings).
    /// Returns `in` or the pass's frame.
    CoreFrame MakeEyes(const CoreFrame& in, float holo, float max_shift,
                       float convergence_depth = 0.0f);
    /// Z-Buffer 3D is on.
    bool ZBufferOn();
    /// Super Resolution, then the Shader, as `settings` say for `game` (its own values, else the
    /// global ones). Off, a tracked frame and Immersive: false, show `in`.
    bool Shade(const CoreFrame& in, SettingsStore* settings, const std::string& game,
               CoreFrame* out);

    /// Waits for the passes' GPU work and lets go of the core's images (a session ends).
    void Idle();
    /// A core stopped: the next game's first depth frame eases in from flat, the screen passes
    /// let go of its images and Super Resolution's history starts again.
    void CoreStopped();
    /// The second half of CoreStopped, after the headset's frame generation let go
    /// (Runtime::CoreStopped's order).
    void ResetHistory();

private:
    bool Upscale(const CoreFrame& in, SettingsStore* settings, const std::string& game,
                 CoreFrame* out);

    DepthShiftPass depth_pass; ///< host3d: Z-Buffer 3D, the core's thread
    std::mutex zbuffer_mutex;
    ZBufferSettings zbuffer;   ///< zbuffer_mutex
    /// Z-Buffer 3D eased in and out over this many core frames (the core's thread).
    static constexpr int kZBufferEaseFrames = 10;
    float zbuffer_ease = 0.0f; ///< 0..1, the core's thread
    bool zbuffer_was_on = false, zbuffer_ease_out_logged = false; ///< the log lines, the core's thread
    Post::PostProcess post; ///< PSXR shaders: the core's thread
    Post::SuperResPass super_res; ///< PSXR super resolution: the core's thread, before `post`
    std::chrono::steady_clock::time_point super_res_log_at{}; ///< PSXR super resolution
    std::chrono::steady_clock::time_point post_log_at{}; ///< PSXR shaders
};

} // namespace PSXR::VR
