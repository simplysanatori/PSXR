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

#include "frame_xr/motion_clarity.h" // PSXR next-picture: Black Frame Insertion (vr_shared)
#include "vr/core_frame.h"
#include "vr/display_period.h"
#include "vr/eye_size.h"
#include "vr/refresh_rate.h"
#include "vr/settings_keys.h"
#include "vr/frame_passes.h"
#include "vr/on_view.h"
#include "vr/stereo/gaze_probe.h"
#include "vr/pacing.h"
#include "vr/pose_lead.h"
#include "vr/post/post_process.h"
#include "vr/post/super_res_pass.h" // PSXR super resolution
#include "vr/framegen/frame_gen.h"   // PSXR frame gen
#include "vr/queue_lock.h"
#include "vr/screen_present.h"
#include "vr/screen_geometry.h"
#include "vr/settings_store.h"
#include "vr/stereo/depth_shift_pass.h"
#include "vr/view_mailbox.h"
#include "vr/frame_hooks.h"
#include "vr/overlay_images.h"
#include "vr/xr_frame_times.h"
#include "vr/vulkan_bridge.h"
#include "vr/xr_actions.h"
#include "vr/xr_includes.h"

namespace PSXR::VR {

namespace Diorama {
class DioramaHost; // PSXR diorama (vr/diorama/diorama_host.h)
}
namespace Vis {
class ControllerPass; // PSXR next-visuals (vr/vis/controller_pass.h)
}

struct RuntimeOptions {
    std::string app_name = "PSXR";
    /// Values the screen reads (settings_keys.h). Null: the defaults.
    SettingsStore* settings = nullptr;
    /// Ask for VR/refresh_rate's rate (120 Hz by default) where the runtime offers a choice
    /// (XR_FB_display_refresh_rate). False: the runtime's own rate stays.
    bool frame_120hz = true;
    /// The menu, the pointer and the pad (vr/shell): called on the XR thread each frame. Null: no
    /// input is read and nothing is drawn over the screen.
    FrameHooks* hooks = nullptr;
    /// PSXR android: the JavaVM* and the activity (a global ref), for xrInitializeLoaderKHR and
    /// XrInstanceCreateInfoAndroidKHR. Null off Android. Meta's runtime wants the activity, not
    /// the application context (a plain context leaves the session in IDLE).
    void* android_vm = nullptr;
    void* android_activity = nullptr;
    /// PSXR next-rows: the folder (with its last '/') where Dynamic Resolution remembers each
    /// game's level (Azahar's dynamic-resolution.txt). Empty: nothing is remembered.
    std::string user_dir;
    /// PSXR next-visuals: where Show Controllers keeps the Steam Frame controllers' models,
    /// converted from the player's own SteamVR on first use (vr/vis/controller_files.h). Empty:
    /// PSXR_MODELS, else none are drawn.
    std::string models_dir;
};

/// PSXR: the layers a frame can really carry. Meta's runtime reports 32 and drops the whole frame
/// (XR_ERROR_LAYER_LIMIT_EXCEEDED) above 16; Azahar VR's LayerLimitFor.
inline uint32_t LayerLimitFor(const std::string& system_name, uint32_t reported) {
    const bool meta = system_name.find("Oculus") != std::string::npos ||
                      system_name.find("Meta") != std::string::npos ||
                      system_name.find("Quest") != std::string::npos;
    return meta && reported > 16 ? 16 : reported;
}

/// PSXR next-picture: the last session offered Background Passthrough (the Qt page's choices).
bool PassthroughOffered();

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
    /// PSXR display: the eye the runtime recommends (SteamVR's per-app Render Resolution on the
    /// Frame), within kMaxImageSide (eye_size.h); `across` eyes side by side in one image. The
    /// fallback before a session. Any thread.
    EyeSize RecommendedEye(uint32_t across = 1) const {
        return EyeFor(rec_eye_w.load(), rec_eye_h.load(), max_eye_w.load(), max_eye_h.load(),
                      across);
    }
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
    /// game before never shows again. Its number, for its CoreStopped.
    [[nodiscard]] uint64_t CoreStarting();
    /// Reset Position: the screen goes in front of the head as it is at the next frame (its yaw
    /// and place; Distance, Height and Size stay). Any thread.
    void RecentreScreen();
    /// A frame is still on its way to the headset (the core's thread): Fast Forward skips the
    /// frame instead of waiting for it, but only while the headset had a picture in the last
    /// kFastForwardGapNs (a game the GPU holds back showed one picture for seconds with Fast
    /// Forward on, the owner's Frame test 2026-12-17); after that it waits as without it.
    bool FrameInFlight();
    static constexpr int64_t kFastForwardGapNs = 50'000'000;

    /// host3d: Z-Buffer 3D's settings (vr/stereo/stereo_screen.h sets them, any thread): while
    /// on, a mono frame with depth is made into two eyes (vr/stereo/depth_shift_pass.h).
    void SetZBuffer(const ZBufferSettings& settings);
    /// host3d: the head's eyes as the XR thread last located them (LOCAL), for GET_VR_FRAME_STATE;
    /// `recentred` true once after each Reset Position. False: none located yet.
    bool LatestViews(CoreFrame::EyeView out[2], bool* recentred);
    /// host3d: the widest the eyes' pictures of the screen may be apart, a share of its width
    /// (IPD / the screen's width, layer_depth.h MaxShift); 1 until known.
    float MaxShift() const {
        return max_shift.load();
    }

    // CoreFrameSink (the core's thread).
    bool WantsFrames() const override;
    void SubmitFrame(const CoreFrame& frame) override;
    bool SubmitLayers(const CoreLayers& layers) override; ///< PSXR diorama
    void CoreStopped(uint64_t core) override;

private:
    std::atomic<double> display_hz{-1.0}; ///< PSXR next-rows: frames last second (Stats' Display)
    /// Where a swapchain's picture has the eyes: one picture for both, one over the other (left on
    /// top), or a layer each.
    enum class EyesIn { One, Stacked, Layers };
    struct Chain {
        XrSwapchain handle = XR_NULL_HANDLE;
        std::vector<VkImage> images;
        uint32_t width = 0, height = 0; ///< of a layer
        uint32_t layers = 1;    ///< 2: a stereo picture, an eye a layer (else stacked, left on top)
        EyesIn eyes = EyesIn::One; ///< what it was made for
        uint32_t index = 0;     ///< the image acquired and waited
        bool acquired = false;  ///< acquired, not waited yet (a wait timed out)
        bool waited = false;    ///< waited, not released yet
        bool has_image = false; ///< an image was released: the layers may show it
        // What the last released image shows.
        bool stereo = false;
        bool tracked = false;
        bool one_picture = false;
        CoreFrame::EyeView view[2];
        float aspect = 4.0f / 3.0f;
        uint64_t serial = 0; ///< the release that put it there
    };
    std::chrono::steady_clock::time_point stacked_since{}; ///< PresentFrame: the first of a row of
                                                           ///< stereo pictures for the screen; the core's thread
    struct Pending {
        bool set = false;
        bool stereo = false;
        bool tracked = false; ///< host3d: shown as a projection layer with `view`
        bool one_picture = false; ///< both eyes see the same picture (drawn for their mean FOV)
        CoreFrame::EyeView view[2];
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
    // PSXR display: Refresh Rate (Azahar VR's, refresh_rate.h), the XR thread.
    int ReadRefreshSetting();
    /// Each frame: `game_live` a game's pictures are coming, `dt_sec` since the frame before.
    void FollowRefreshRate(bool game_live, bool bfi_on, double dt_sec); // next-picture: bfi_on
    int refresh_setting = Keys::kRefreshRateDefault; ///< VR/refresh_rate, read once a second
    int chosen_hz = 0;              ///< the rate asked for last (0: the session's own)
    float native_refresh_hz = 0.0f; ///< the rate the session started at
    RefreshRate::AutoSelector auto_refresh;
    /// PSXR display: the runtime's eye image (xrEnumerateViewConfigurationViews), 0 before.
    std::atomic<uint32_t> rec_eye_w{0}, rec_eye_h{0}, max_eye_w{0}, max_eye_h{0};
    /// `width` x `height`: an eye's. Layers: each up to the runtime's largest image (stacked eyes get
    /// half of its height each: 1728 on the Frame). The core's thread.
    bool EnsureSwapchain(uint32_t width, uint32_t height, EyesIn eyes);
    void DestroyChain(Chain& chain);                       ///< under screens_mutex
    void WaitReleased();                                   ///< the core's thread
    void LogSummary(double seconds);
    /// PSXR shaders: Super Resolution and the Shader rows' pass over `in` (the core's thread;
    /// vr/frame_passes.h); true: show `out`.
    bool ShadeFrame(const CoreFrame& in, CoreFrame* out);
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
    /// host3d, the XR thread: Window Parallax's move and MaxShift from the eyes against the
    /// screen's placement.
    void UpdateWindowParallax(const Screen::Placement& place, const XrView located[2], bool ok);
    /// host3d, the XR thread: `projection` showing a tracked chain.
    void MakeProjection(const Chain& c);
    bool HasExtension(const char* name) const;

    RuntimeOptions options;
    std::unique_ptr<VulkanBridge> vulkan;
    QueueLock queue_lock;
    ScreenPresenter presenter;
    /// host3d's Z-Buffer 3D, PSXR's Super Resolution and Shader: the core's thread.
    FramePasses passes;
    GazeProbe gaze_probe; ///< Eye-Tracked Convergence, the core's thread
    ViewMailbox views;         ///< host3d: XR thread -> GET_VR_FRAME_STATE
    /// imm-polish: how far ahead the core's eyes are located, from the tracked pictures' first
    /// displays (the XR thread).
    PoseLead pose_lead;
    std::atomic<bool> pose_lead_reset{false}; ///< a core starts: the XR thread resets pose_lead
    std::atomic<uint32_t> recentres{0};
    uint32_t recentres_told = 0; ///< the core's thread (LatestViews)
    std::atomic<float> holo{0.0f};      ///< Window Parallax's move, the XR thread's
    std::atomic<float> max_shift{1.0f}; ///< MaxShift(), the XR thread's
    DepthShift::HoloFollow holo_follow; ///< the XR thread
    XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerProjectionView projection_views[2] = {
        {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    std::unique_ptr<Diorama::DioramaHost> diorama; ///< PSXR diorama: 2D games' layers
    /// PSXR next-visuals: Show Controllers' models; a tracked frame was the projection layer the
    /// refresh before.
    std::unique_ptr<Vis::ControllerPass> controllers;
    bool tracked_last = false;
    bool models_room_logged = false;
    bool projection_clash_logged = false; ///< the XR thread: tracked frame and Diorama at once
    FrameGen::FrameGen frame_gen; ///< PSXR frame gen: Stage on the core's thread, Refresh on the XR one
    ScreenPresenter fg_presenter;  ///< PSXR frame gen: the XR thread's draws into fg_chain
    bool fg_presenter_ok = false;
    std::mutex fg_mutex; ///< PSXR frame gen: a refresh's pick and draw against the game's stop
    std::atomic<bool> fg_tracked{false}; ///< PSXR frame gen: the last picture shown was tracked
    float fg_asked_hz = 0.0f;      ///< PSXR frame gen: the refresh rate it asked for (0: none)
    XrActions actions;    ///< the XR thread, after CreateInstance
    bool actions_ok = false;
    std::string profile;  ///< the XR thread
    OverlayImages overlays; ///< the XR thread
    uint64_t xr_frame = 0;
    XrFrameTimes frame_times; ///< the XR thread
    /// The XR thread: a second's time inside a runtime call.
    struct RuntimeTime {
        double sum_ms = 0.0, max_ms = 0.0;
        int calls = 0;
        template <typename F>
        auto Of(F&& f) {
            const auto from = std::chrono::steady_clock::now();
            const auto result = f();
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            sum_ms += ms;
            max_ms = ms > max_ms ? ms : max_ms;
            calls++;
            return result;
        }
        std::pair<double, double> Take() {
            const std::pair<double, double> r{calls > 0 ? sum_ms / calls : 0.0, max_ms};
            sum_ms = max_ms = 0.0;
            calls = 0;
            return r;
        }
    };
    RuntimeTime runtime_time[2]; ///< xrBeginFrame, xrEndFrame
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
    // PSXR android: Background Passthrough through the runtime's own extension (Azahar VR's): Meta's
    // XR_FB_passthrough, HTC's XR_HTC_passthrough. Not on the Frame (no extension asked for there).
    bool SyncPassthrough(bool want); // the XR thread, each frame: true while it shows
    void DestroyPassthrough();
    bool fb_passthrough_supported = false;
    bool htc_passthrough_supported = false;
    // PSXR next-picture: Azahar VR's alpha-blend passthrough (session.cpp CreateXrInstance, hud.cpp
    // PassthroughLayer, app.cpp's frame end): the runtime offers XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND
    // (SteamVR on the Frame), and the room shows behind a clear projection layer. An extension, where
    // there is one, shows it instead (Azahar's standalone builds).
    bool alpha_blend_supported = false;
    bool PassthroughSupported() const {
        return alpha_blend_supported || fb_passthrough_supported || htc_passthrough_supported;
    }
    int backdrop_uploaded = -1; ///< what OverlayImage::Backdrop holds: 0 clear, 1 + the Key Colour
    // PSXR next-picture: Black Frame Insertion (Azahar VR's app.cpp Motion Clarity block, the Off
    // and Wide modes' row): the scheduler, its log, the 120 Hz gate, the layer room; the XR thread.
    bool BfiSetting(const std::string& game) const;
    FrameXr::MotionClarity::Scheduler clarity;
    FrameXr::MotionClarity::Log clarity_log;
    FrameXr::MotionClarity::RateGate clarity_rate;
    FrameXr::MotionClarity::BackingRoom backing_room;
    uint32_t backing_room_logged = 0;
    bool backing_uploaded = false;
    std::size_t others_last = 0; ///< the last frame's layers besides the screens and backings
    int background_logged = -1; ///< the last background line's state (Azahar's, once per change)
    XrPassthroughFB fb_passthrough = XR_NULL_HANDLE;
    XrPassthroughLayerFB fb_passthrough_layer = XR_NULL_HANDLE;
    bool fb_passthrough_running = false;
    XrPassthroughHTC htc_passthrough = XR_NULL_HANDLE;
    uint32_t htc_wanted_frames = 0;
    uint32_t max_width = 4096, max_height = 4096;
    VkFormat swapchain_format = VK_FORMAT_UNDEFINED;
    VkQueue queue = VK_NULL_HANDLE;

    std::atomic<XrSessionState> state{XR_SESSION_STATE_UNKNOWN};
    std::atomic<bool> running{false};       ///< between xrBeginSession and STOPPING
    std::atomic<bool> session_ended{false}; ///< EXITING or LOSS_PENDING
    std::atomic<bool> lost{false};
    std::atomic<bool> quit{false};          ///< the threads end
    std::atomic<bool> core_stopped{false};
    std::mutex core_mutex;     ///< core_stopped and screen_live, against the last core's number
    uint64_t core_started = 0; ///< CoreStarting's count
    /// The chain holds a picture of the running core (false from CoreStopped to its next
    /// release): the screen's layers are left out while false.
    std::atomic<bool> screen_live{false};
    std::atomic<bool> recentre{false};
    std::atomic<int64_t> last_submit_ns{0}; ///< steady clock, the last SubmitFrame handed over
    /// Where the screen is placed from (LOCAL): the head's yaw and place at the last Reset
    /// Position; LOCAL's origin until then. The XR thread.
    XrPosef anchor{{0, 0, 0, 1}, {0, 0, 0}};
    /// PSXR display: a grip placed and sized the screen (FrameOverlay::screen_move): it stays
    /// there, whatever Distance and Height say, until Reset Position. The XR thread.
    bool screen_moved = false;
    XrPosef moved_pose{{0, 0, 0, 1}, {0, 0, 0}};
    float moved_height = 1.0f;
    /// PSXR display: the screen as shown last frame, for the hooks (FrameInput::screen).
    ScreenShown screen_shown;
    float immersive_tan = 0.0f; ///< FrameInput's, for the next frame
    bool eyes_shown_ok = false;                                  ///< PSXR display: FrameInput::eyes
    XrView eyes_shown[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};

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
    std::atomic<int64_t> period_ns{0};       ///< the display's own (display_period.h)
    std::atomic<int64_t> paced_period_ns{0}; ///< the runtime's, longer while frames are missed
    DisplayPeriod display_period;            ///< the XR thread's
    OnView on_view; ///< the XR thread's
    std::atomic<double> core_fps{0.0};
};

} // namespace PSXR::VR
