// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen: the session's side of Frame Generation, as Azahar VR drives its runner
// (controller_models.cpp: g.frame_gen.Process each XR frame, steady_clock now, the display rate).
// The core's thread stages each picture it shows (StageFrame); the XR thread, each refresh, lets
// the runner pick the frame for this refresh and draws it into its own swapchain (fg_chain), which
// the frame loop shows instead of the screen's. Without it (Off, no DLL, nothing staged) the
// screen's own swapchain shows, as always. On its own here so session.cpp only has the hooks.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "vr/log.h"
#include "vr/platform.h"
#include "vr/session.h"
#include "vr/settings_keys.h"
#include "vr/xr_loader.h"

namespace PSXR::VR {
namespace {

uint32_t RoundUp64(uint32_t v) {
    return (v + 63u) / 64u * 64u;
}

} // namespace

void Runtime::StageFrame(const CoreFrame& shown) {
    SettingsStore* settings = options.settings;
    if (!settings || shown.tracked) {
        return; // a tracked frame is drawn for the head's pose: no made-up frames for it
    }
    std::string game;
    {
        std::scoped_lock lock{game_mutex};
        game = game_key;
    }
    const auto value = [&](const char* key, double fallback) {
        const double global = settings->GetDouble(key, fallback);
        return game.empty() ? global : settings->GetDouble(PerGameKey(key, game), global);
    };
    if (shown.tracked ||
        value(Keys::kImmersiveMode, Keys::kImmersiveModeDefault ? 1.0 : 0.0) != 0.0) { // host3d's key
        return; // drawn for the head's pose, or Immersive: never interpolated
    }
    const auto mode = static_cast<uint32_t>(
        std::max(0L, std::lround(value(Keys::kFrameGen, Keys::kFrameGenDefault))));
    frame_gen.Stage(shown, mode);
}

bool Runtime::FrameGenRefresh(const std::string& game, int64_t period, bool should_render) {
    SettingsStore* settings = options.settings;
    if (!settings || !fg_presenter_ok) {
        return false;
    }
    std::scoped_lock fg_lock{fg_mutex}; // CoreStopped resets the runner: not mid-draw
    const auto value = [&](const char* key, double fallback) {
        const double global = settings->GetDouble(key, fallback);
        return game.empty() ? global : settings->GetDouble(PerGameKey(key, game), global);
    };
    uint32_t mode = static_cast<uint32_t>(
        std::max(0L, std::lround(value(Keys::kFrameGen, Keys::kFrameGenDefault))));
    // A tracked frame is never staged (StageFrame); Immersive Mode (host3d's key) and no live
    // screen leave Frame Generation off: a made-up frame would be for a pose the head has left.
    if (value(Keys::kImmersiveMode, Keys::kImmersiveModeDefault ? 1.0 : 0.0) != 0.0 ||
        !screen_live.load()) {
        mode = 0;
    }
    const auto flow = static_cast<uint32_t>(
        std::lround(value(Keys::kFrameGenFlow, Keys::kFrameGenFlowDefault)));
    FollowRefreshRate(mode);
    // The image drawn last refresh goes to the runtime now that its GPU work is done (a refresh
    // late: the XR thread never waits for a generation it just submitted).
    auto& xr = Xr();
    if (fg_chain.waited) {
        fg_presenter.Wait();
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        queue_lock.With([&] { return xr.xrReleaseSwapchainImage(fg_chain.handle, &ri); });
        fg_chain.waited = false;
        fg_chain.has_image = fg_chain.has_image || fg_chain.serial > 0;
    }
    const float display_hz = period > 0 ? static_cast<float>(1e9 / static_cast<double>(period)) : 0.0f;
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    FrameGen::Shown pick;
    if (!frame_gen.Refresh(now, mode, flow, display_hz, &pick) || !should_render) {
        return false;
    }
    const bool on_view = fg_chain.has_image; // what this refresh shows: the one just released

    // fg_chain: grown only, rounded (as the screen's), changed only while FOCUSED once it exists.
    const uint32_t want_w = pick.width;
    const uint32_t want_h = pick.stereo ? pick.height * 2 : pick.height;
    if (!fg_chain.handle || ((fg_chain.width < want_w || fg_chain.height < want_h) &&
                             state.load() == XR_SESSION_STATE_FOCUSED)) {
        const uint32_t w = std::min(RoundUp64(std::max(want_w, fg_chain.width)), max_width);
        const uint32_t h = std::min(RoundUp64(std::max(want_h, fg_chain.height)), max_height);
        XrSwapchain made = XR_NULL_HANDLE;
        XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        ci.format = swapchain_format;
        ci.sampleCount = 1;
        ci.width = w;
        ci.height = h;
        ci.faceCount = 1;
        ci.arraySize = 1;
        ci.mipCount = 1;
        const XrResult r = queue_lock.With([&] { return xr.xrCreateSwapchain(session, &ci, &made); });
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("lsfg: xrCreateSwapchain %ux%u: %s", w, h, ResultName(r));
            return on_view;
        }
        DestroyFgChain();
        uint32_t count = 0;
        xr.xrEnumerateSwapchainImages(made, 0, &count, nullptr);
        std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        xr.xrEnumerateSwapchainImages(made, count, &count,
                                      reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
        fg_chain.handle = made;
        fg_chain.width = w;
        fg_chain.height = h;
        for (const auto& image : images) {
            fg_chain.images.push_back(image.image);
        }
        fg_presenter.AddTargets(fg_chain.images, swapchain_format, w, h);
        VR_LOG_INFO("lsfg: screen swapchain %ux%u, %u images", w, h, count);
    }
    if (!fg_chain.acquired) {
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (XR_FAILED(queue_lock.With(
                [&] { return xr.xrAcquireSwapchainImage(fg_chain.handle, &ai, &fg_chain.index); }))) {
            return on_view;
        }
        fg_chain.acquired = true;
    }
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = 4'000'000; // the XR thread: half a refresh at most, else the image before shows
    if (xr.xrWaitSwapchainImage(fg_chain.handle, &wi) != XR_SUCCESS) {
        return on_view; // kept acquired: the next refresh waits for it again
    }
    fg_chain.acquired = false;
    fg_chain.waited = true;

    CoreFrame f;
    for (int e = 0; e < 2; e++) {
        ScreenImage& img = e == 0 ? f.color : f.right;
        img.image = pick.image[e];
        img.view = pick.view[e];
        img.format = VK_FORMAT_R8G8B8A8_UNORM;
        img.layout = pick.layout;
        img.width = pick.width;
        img.height = pick.height;
        img.scale = std::max(1u, pick.scale);
        f.eye_rect[e] = {0, 0, pick.width, pick.height};
    }
    f.stereo = pick.stereo;
    if (!pick.stereo) {
        f.right = {};
        f.eye_rect[1] = {};
    }
    f.aspect = pick.aspect;
    ScreenPresenter::Region regions[2];
    if (pick.stereo) {
        regions[0] = {0.0f, 0.0f, 1.0f, 0.5f};
        regions[1] = {0.0f, 0.5f, 1.0f, 0.5f};
    }
    // Released at the next refresh, once its GPU work is done (as the release thread does for the
    // screen's); the layer shows the one released above.
    if (fg_presenter.Draw(f, fg_chain.images[fg_chain.index], regions, pick.stereo)) {
        fg_chain.serial++;
    }
    fg_chain.stereo = pick.stereo;
    fg_chain.aspect = pick.aspect;
    return on_view;
}

void Runtime::DestroyFgChain() {
    if (!fg_chain.handle) {
        return;
    }
    fg_presenter.Idle();
    if (fg_chain.waited) {
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        queue_lock.With([&] { return Xr().xrReleaseSwapchainImage(fg_chain.handle, &ri); });
    }
    fg_presenter.ForgetTargets(fg_chain.images);
    queue_lock.With([&] { return Xr().xrDestroySwapchain(fg_chain.handle); });
    fg_chain = {};
}

// Frame Generation's targets 90 and 120 ask for that refresh rate where the runtime offers it
// (XR_FB_display_refresh_rate), so each made frame has a refresh of its own; anything else gives
// back the rate the session asked for at start (RequestRefreshRate: 120 on the Steam Frame).
void Runtime::FollowRefreshRate(uint32_t mode) {
    auto& xr = Xr();
    if (!xr.xrRequestDisplayRefreshRateFB || !xr.xrEnumerateDisplayRefreshRatesFB ||
        !HasExtension(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME)) {
        return;
    }
    const int target = FrameGen::FrameGenTargetFps(mode);
    float want = target >= 90 && FrameGen::GetFrameGenState() == FrameGen::FrameGenState::Active
                     ? static_cast<float>(target)
                     : 0.0f;
    if (want == fg_asked_hz) {
        return;
    }
    if (want == 0.0f) {
        // Back to the session's own: 120 on the Steam Frame, else what the runtime chose.
        const bool frame = Platform::kMaySteamFrame &&
                           Platform::IsSteamFrameRuntime(runtime_name, system_name);
        fg_asked_hz = 0.0f;
        if (frame && options.frame_120hz) {
            const XrResult r = xr.xrRequestDisplayRefreshRateFB(session, 120.0f);
            VR_LOG_INFO("lsfg: refresh rate back to 120 Hz: %s", ResultName(r));
        }
        return;
    }
    uint32_t n = 0;
    std::vector<float> rates;
    if (XR_SUCCEEDED(xr.xrEnumerateDisplayRefreshRatesFB(session, 0, &n, nullptr)) && n > 0) {
        rates.resize(n);
        if (XR_FAILED(xr.xrEnumerateDisplayRefreshRatesFB(session, n, &n, rates.data()))) {
            rates.clear();
        }
    }
    fg_asked_hz = want; // asked once per choice, offered or not
    if (std::none_of(rates.begin(), rates.end(),
                     [&](float hz) { return std::abs(hz - want) < 0.5f; })) {
        VR_LOG_INFO("lsfg: %.0f Hz is not offered: the rate stays", want);
        return;
    }
    const XrResult r = xr.xrRequestDisplayRefreshRateFB(session, want);
    VR_LOG_INFO("lsfg: refresh rate %.0f Hz for Frame Generation: %s", want, ResultName(r));
}

} // namespace PSXR::VR
