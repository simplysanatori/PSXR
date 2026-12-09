// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: the OpenXR runtime for PSXR, after Azahar VR's FrameXr::Runtime
// (src/frame_xr/session.{h,cpp} and app.cpp's frame loop, fix/super-res-stabilise b10dbbfca),
// cut down to one game screen: instance, system and Vulkan through XR_KHR_vulkan_enable2
// (vulkan_bridge.h), the session and its spaces, the screen's swapchain, the frame loop on its own
// thread, and the screen pass's release thread. Kept from Azahar: one projection layer at most
// (layer_plan.h; none yet), swapchains only replaced while FOCUSED and the old one shown until the
// new one has a picture (retired_swapchains.h), the shared queue lock around every runtime call
// that may use the queue, the per-second summary line, the 120 Hz request on the Steam Frame, the
// pacing gate. vr-menu: the controllers' actions (xr_actions.h) and the overlays drawn over the
// screen (frame_hooks.h, overlay_images.h); the menu itself is the hooks' (vr/shell). Left out for
// later lanes: passthrough, HUD, flat mode.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "vr/core_frame.h"
#include "vr/pacing.h"
#include "vr/post/post_process.h"
#include "vr/post/super_res_pass.h" // PSXR super resolution
#include "vr/framegen/frame_gen.h"   // PSXR frame gen
#include "vr/queue_lock.h"
#include "vr/screen_present.h"
#include "vr/settings_store.h"
#include "vr/frame_hooks.h"
#include "vr/overlay_images.h"
#include "vr/xr_frame_times.h"
#include "vr/vulkan_bridge.h"
#include "vr/xr_actions.h"
#include "vr/xr_includes.h"

namespace PSXR::VR {

struct RuntimeOptions {
    std::string app_name = "PSXR";
    /// Values the screen reads (settings_keys.h). Null: the defaults.
    SettingsStore* settings = nullptr;
    /// Ask for 120 Hz on the Steam Frame (XR_FB_display_refresh_rate). Other headsets keep theirs.
    bool frame_120hz = true;
    /// The menu, the pointer and the pad (vr/shell): called on the XR thread each frame. Null: no
    /// input is read and nothing is drawn over the screen.
    FrameHooks* hooks = nullptr;
};

/// One XR session showing one core's picture on a floating screen. Start order: CreateInstance,
/// then the host makes its Vulkan instance and device through Vulkan() (VulkanHooks), then
/// Start(queue). Stop order: the core stops (CoreStopped), RequestExit + WaitEnded, Shutdown. Between games
/// the session stays: CoreStopped, then CoreStarting for the next core
/// (session, then the Vulkan device and instance, then the XR instance).
class Runtime final : public CoreFrameSink {
public:
    explicit Runtime(RuntimeOptions options);
    ~Runtime() override;

    /// Loads the OpenXR loader, makes the XR instance and finds the headset.
    bool CreateInstance();
    VulkanBridge* Vulkan() {
        return vulkan.get();
    }
    QueueLock& Queue() {
        return queue_lock;
    }
    const std::string& RuntimeName() const {
        return runtime_name;
    }

    /// The device is made: the session, the screen pass and the threads. `queue` is queue 0 of
    /// the bridge's queue family, the one the session binds and every core submits on.
    bool Start(VkQueue queue);
    /// The core's frame rate (retro_system_av_info::timing.fps): the pacing's game period.
    void SetCoreFps(double fps);
    /// Asks the runtime to end the session (xrRequestExitSession), for a clean xrEndSession.
    void RequestExit();
    /// Waits until the session ended (EXITING or lost) or `timeout_ms` passed.
    bool WaitEnded(int timeout_ms);
    /// True once the session ended or the instance is lost (the user quit in the headset).
    bool Ended() const {
        return session_ended.load() || lost.load();
    }
    void Shutdown();

    /// The running game's per-game key (menu_settings.h): the screen reads its own values first.
    /// Empty: the global ones.
    void SetGame(const std::string& key);
    /// The settings the screen reads (RuntimeOptions::settings; null: none).
    SettingsStore* Settings() const {
        return options.settings;
    }
    /// A core starts (any thread, before its first frame): frames are wanted again after a
    /// CoreStopped. The screen stays off until the new core's first picture is released, so the
    /// game before never shows again.
    void CoreStarting();
    /// Reset Position: the screen goes in front of the head as it is at the next frame (its yaw
    /// and place; Distance, Height and Size stay). Any thread.
    void RecentreScreen();
    /// A frame is still on its way to the headset (the core's thread): Fast Forward skips the
    /// frame instead of waiting for it.
    bool FrameInFlight();

    // CoreFrameSink (the core's thread).
    bool WantsFrames() const override;
    void SubmitFrame(const CoreFrame& frame) override;
    void CoreStopped() override;

private:
    struct Chain {
        XrSwapchain handle = XR_NULL_HANDLE;
        std::vector<VkImage> images;
        uint32_t width = 0, height = 0;
        uint32_t index = 0;     ///< the image acquired and waited
        bool acquired = false;  ///< acquired, not waited yet (a wait timed out)
        bool waited = false;    ///< waited, not released yet
        bool has_image = false; ///< an image was released: the layers may show it
        // What the last released image shows.
        bool stereo = false;
        float aspect = 4.0f / 3.0f;
        uint64_t serial = 0; ///< the release that put it there
    };
    struct Pending {
        bool set = false;
        bool stereo = false;
        float aspect = 4.0f / 3.0f;
        uint64_t picture = 0;
    };

    bool CreateSession();
    void DestroySession();
    void FrameLoop();
    void ReleaseLoop();
    bool PollEvents();
    void OnState(XrSessionState new_state);
    void RequestRefreshRate();
    bool EnsureSwapchain(uint32_t width, uint32_t height); ///< the core's thread
    void DestroyChain(Chain& chain);                       ///< under screens_mutex
    void WaitReleased();                                   ///< the core's thread
    void LogSummary(double seconds);
    /// PSXR shaders: runs the Shader rows' pass over `in` (the core's thread); true: show `out`.
    bool ShadeFrame(const CoreFrame& in, CoreFrame* out);
    /// PSXR super resolution: the Super Resolution rows' pass over `in`, before the Shader (the
    /// core's thread; vr/post/session_super_res.cpp); true: `out` is the upscaled frame.
    bool UpscaleFrame(const CoreFrame& in, const std::string& game, CoreFrame* out);
    /// SubmitFrame's drawing and hand-off (PSXR frame gen: split off; true: drawn).
    bool PresentFrame(const CoreFrame& frame);
    /// PSXR frame gen (vr/framegen/session_frame_gen.cpp): the core's thread hands the shown
    /// frame to Frame Generation; the XR thread, each refresh, draws what it picks into its own
    /// swapchain (true: show `fg_chain` this refresh instead of the screen's).
    void StageFrame(const CoreFrame& shown);
    bool FrameGenRefresh(const std::string& game, int64_t period_ns, bool should_render);
    void FollowRefreshRate(uint32_t mode); ///< Frame Generation's 90 and 120 (the XR thread)
    void DestroyFgChain();
    void Recentre(XrTime time); ///< the XR thread
    bool HasExtension(const char* name) const;

    RuntimeOptions options;
    std::unique_ptr<VulkanBridge> vulkan;
    QueueLock queue_lock;
    ScreenPresenter presenter;
    Post::PostProcess post; ///< PSXR shaders: the core's thread, like the presenter
    Post::SuperResPass super_res; ///< PSXR super resolution: the core's thread, before `post`
    std::chrono::steady_clock::time_point super_res_log_at{}; ///< PSXR super resolution
    FrameGen::FrameGen frame_gen; ///< PSXR frame gen: Stage on the core's thread, Refresh on the XR one
    ScreenPresenter fg_presenter;  ///< PSXR frame gen: the XR thread's draws into fg_chain
    bool fg_presenter_ok = false;
    std::mutex fg_mutex; ///< PSXR frame gen: a refresh's pick and draw against the game's stop
    float fg_asked_hz = 0.0f;      ///< PSXR frame gen: the refresh rate it asked for (0: none)
    std::chrono::steady_clock::time_point post_log_at{}; ///< PSXR shaders
    XrActions actions;    ///< the XR thread, after CreateInstance
    bool actions_ok = false;
    std::string profile;  ///< the XR thread
    OverlayImages overlays; ///< the XR thread
    uint64_t xr_frame = 0;
    XrFrameTimes frame_times; ///< the XR thread
    std::mutex game_mutex;
    std::string game_key; ///< game_mutex
    Pacing pacing;

    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace local_space = XR_NULL_HANDLE;
    XrSpace view_space = XR_NULL_HANDLE;
    std::vector<std::string> enabled_extensions;
    std::string runtime_name, system_name;
    uint32_t max_layers = 16;
    uint32_t max_width = 4096, max_height = 4096;
    VkFormat swapchain_format = VK_FORMAT_UNDEFINED;
    VkQueue queue = VK_NULL_HANDLE;

    std::atomic<XrSessionState> state{XR_SESSION_STATE_UNKNOWN};
    std::atomic<bool> running{false};       ///< between xrBeginSession and STOPPING
    std::atomic<bool> session_ended{false}; ///< EXITING or LOSS_PENDING
    std::atomic<bool> lost{false};
    std::atomic<bool> quit{false};          ///< the threads end
    std::atomic<bool> core_stopped{false};
    /// The chain holds a picture of the running core (false from CoreStopped to its next
    /// release): the screen's layers are left out while false.
    std::atomic<bool> screen_live{false};
    std::atomic<bool> recentre{false};
    /// Where the screen is placed from (LOCAL): the head's yaw and place at the last Reset
    /// Position; LOCAL's origin until then. The XR thread.
    XrPosef anchor{{0, 0, 0, 1}, {0, 0, 0}};

    // The screen. Order: screens_mutex, then the queue lock (as in Azahar's EndFrame).
    std::mutex screens_mutex;
    Chain chain;     ///< the producer acquires and the release thread releases only this one
    Chain old_chain; ///< the one before, on view until `chain` has an image
    Chain fg_chain;  ///< PSXR frame gen: the XR thread's own screen swapchain
    bool old_chain_done = false; ///< `chain` was on view: `old_chain` may go (screens_mutex)
    /// Held by SubmitFrame throughout: the session's end waits for the frame being drawn.
    std::mutex produce_mutex;
    uint64_t release_serial = 0;

    // Hand-off from the core's thread to the release thread (one frame in flight).
    std::mutex handoff_mutex;
    std::condition_variable handoff_cv;
    Pending pending;

    std::thread frame_thread;
    std::thread release_thread;
    std::mutex ended_mutex;
    std::condition_variable ended_cv;

    // Per second (the summary line).
    std::atomic<uint32_t> s_frames{0}, s_shown{0}, s_layers{0}, s_releases{0}, s_draws{0},
        s_timeouts{0}, s_dropped{0}, s_unfinished{0};
    std::atomic<int64_t> period_ns{0};
    std::atomic<double> core_fps{0.0};
};

} // namespace PSXR::VR
