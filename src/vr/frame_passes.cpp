// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/frame_passes.h"

#include <algorithm>
#include <cmath>

#include "vr/log.h"
#include "vr/post/shader_files.h"
#include "vr/settings_keys.h"

namespace PSXR::VR {

bool FramePasses::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
                       VkDevice device, uint32_t queue_family, VkQueue queue,
                       QueueLock* queue_lock) {
    const bool depth_ok = depth_pass.Init(gipa, instance, gpu, device, queue_family, queue, queue_lock);
    if (!depth_ok) {
        VR_LOG_ERROR("xr: no Z-Buffer 3D");
    }
    // PSXR shaders: no pass is no shader, not a failed start.
    if (!post.Init(gipa, instance, gpu, device, queue_family, queue, queue_lock)) {
        post.Shutdown();
    }
    // PSXR super resolution: the same.
    if (!super_res.Init(gipa, instance, gpu, device, queue_family, queue, queue_lock)) {
        super_res.Shutdown();
    }
    return depth_ok;
}

void FramePasses::Shutdown() {
    depth_pass.Shutdown();
    post.Shutdown();      // PSXR shaders
    super_res.Shutdown(); // PSXR super resolution
}

void FramePasses::SetZBuffer(const ZBufferSettings& settings) {
    std::scoped_lock lock{zbuffer_mutex};
    zbuffer = settings;
}

CoreFrame FramePasses::MakeEyes(const CoreFrame& core_frame, float holo, float max_shift) {
    // host3d: Z-Buffer 3D makes both eyes of a mono picture from its depth; the frame goes on as
    // a stereo one of the pass's image.
    ZBufferSettings zb;
    {
        std::scoped_lock lock{zbuffer_mutex};
        zb = zbuffer;
    }
    // Eased in over kZBufferEaseFrames when the core starts sending depth, and out when it stops
    // (PSP sends none for a 2D menu): the last shift map over the flat picture, fading (Azahar's
    // eased convergence is the model). A tracked frame or Z-Buffer 3D off: flat at once.
    const bool can_shift = zb.on && !core_frame.stereo && !core_frame.tracked;
    const bool has_depth = core_frame.depth.image != VK_NULL_HANDLE;
    constexpr float kStep = 1.0f / static_cast<float>(kZBufferEaseFrames);
    if (!can_shift) {
        zbuffer_ease = 0.0f;
    } else if (has_depth) {
        zbuffer_ease = std::min(1.0f, zbuffer_ease + kStep);
    } else {
        zbuffer_ease = depth_pass.CanReuseMap(core_frame) ? std::max(0.0f, zbuffer_ease - kStep)
                                                          : 0.0f;
    }
    if ((zbuffer_ease > 0.0f) != zbuffer_was_on) {
        zbuffer_was_on = zbuffer_ease > 0.0f;
        VR_LOG_INFO("Z-Buffer 3D: %s", zbuffer_was_on ? "depth again, easing in" : "flat (eased out)");
    } else if (zbuffer_was_on && !has_depth && can_shift && !zbuffer_ease_out_logged) {
        zbuffer_ease_out_logged = true;
        VR_LOG_INFO("Z-Buffer 3D: no depth from the core, easing out");
    }
    if (has_depth) {
        zbuffer_ease_out_logged = false;
    }
    // Smoothstep: no sudden start or stop of the move.
    zb.strength = zbuffer_ease * zbuffer_ease * (3.0f - 2.0f * zbuffer_ease);
    CoreFrame shifted;
    const bool made = can_shift && zbuffer_ease > 0.0f &&
                      depth_pass.Make(core_frame, zb, holo, max_shift, &shifted);
    if (!made) {
        return core_frame;
    }
    // The eyes are the picture's own size: the console's grid stays (the Shader pass reads it).
    shifted.color.scale = core_frame.color.scale;
    shifted.color.max_scale = core_frame.color.max_scale;
    return shifted;
}

// PSXR shaders: the Shader rows (the game's own values, else the global ones). Off, a tracked frame
// (shown as a projection layer, no screen) and Immersive show the core's picture as it is.
bool FramePasses::Shade(const CoreFrame& in, SettingsStore* settings, const std::string& game,
                        CoreFrame* out) {
    if (!settings || in.tracked) {
        return false;
    }
    const auto value = [&](const char* key, double fallback) {
        const double global = settings->GetDouble(key, fallback);
        return game.empty() ? global : settings->GetDouble(PerGameKey(key, game), global);
    };
    if (value(Keys::kImmersiveMode, Keys::kImmersiveModeDefault ? 1.0 : 0.0) != 0.0) {
        return false; // Immersive Mode (host3d's key): no screen
    }
    // ==== PSXR super resolution: before the Shader, as in Azahar ====
    CoreFrame upscaled;
    const bool up = Upscale(in, settings, game, &upscaled);
    const CoreFrame& shade_in = up ? upscaled : in;
    // ==== end PSXR super resolution ====
    Post::PostParams params;
    params.shader = static_cast<Post::PostShaderId>(
        std::lround(value(Keys::kShader, Keys::kShaderDefault)));
    if (params.shader == Post::PostShaderId::Off) {
        if (up) { // PSXR super resolution
            *out = upscaled;
        }
        return up;
    }
    params.strength =
        static_cast<float>(value(Keys::kShaderStrength, Keys::kShaderStrengthDefault) / 100.0);
    params.curvature =
        static_cast<float>(value(Keys::kCrtCurvature, Keys::kCrtCurvatureDefault) / 100.0);
    if (params.shader == Post::PostShaderId::Custom) {
        const std::string global = settings->GetString(Keys::kCustomShader, "");
        params.custom = Post::ResolveCustomShader(
            game.empty() ? global : settings->GetString(PerGameKey(Keys::kCustomShader, game), global));
    }
    const bool drawn = post.Apply(shade_in, params, out); // PSXR super resolution: shade_in
    const auto now = std::chrono::steady_clock::now();
    if (now - post_log_at >= std::chrono::seconds(1)) {
        post_log_at = now;
        const double ms = post.TakeGpuMs();
        if (ms >= 0.0) {
            VR_LOG_INFO("post: %s %ux%u per eye (%s), strength %.0f%%, curvature %.0f%%, GPU %.3f ms "
                        "a frame",
                        Post::ShaderLabel(params.shader), out->eye_rect[0].width,
                        out->eye_rect[0].height, in.stereo ? "stereo" : "mono",
                        params.strength * 100.0f, params.curvature * 100.0f, ms);
        }
    }
    if (!drawn && up) { // PSXR super resolution: a Shader not ready yet shows the upscaled frame
        *out = upscaled;
        return true;
    }
    return drawn;
}

// PSXR super resolution: the rows' values, the game's own, else the global ones. Shade has
// already left out a tracked frame and Immersive (Super Resolution is a screen pass, like the
// Shader).
bool FramePasses::Upscale(const CoreFrame& in, SettingsStore* settings, const std::string& game,
                          CoreFrame* out) {
    if (!settings) {
        return false;
    }
    const auto value = [&](const char* key, double fallback) {
        const double global = settings->GetDouble(key, fallback);
        return game.empty() ? global : settings->GetDouble(PerGameKey(key, game), global);
    };
    Post::SuperResParams params;
    const long mode = std::lround(value(Keys::kSuperResolution, Keys::kSuperResolutionDefault));
    if (mode <= 0 || mode > static_cast<long>(Post::SuperResMode::Sgsr2)) {
        return false;
    }
    params.mode = static_cast<Post::SuperResMode>(mode);
    params.sharpness = static_cast<float>(
        value(Keys::kSuperResolutionSharpness, Keys::kSuperResolutionSharpnessDefault) / 100.0);
    const bool drawn = super_res.Apply(in, params, out);
    const auto now = std::chrono::steady_clock::now();
    if (now - super_res_log_at >= std::chrono::seconds(1)) {
        super_res_log_at = now;
        const double ms = super_res.TakeGpuMs();
        if (ms >= 0.0 && drawn) {
            VR_LOG_INFO("super resolution: %s %ux%u -> %ux%u per eye (%s), sharpness %.0f%%, GPU "
                        "%.3f ms a frame",
                        Post::SuperResLabel(params.mode), in.eye_rect[0].width,
                        in.eye_rect[0].height, out->eye_rect[0].width, out->eye_rect[0].height,
                        in.stereo ? "stereo" : "mono", params.sharpness * 100.0f, ms);
        }
    }
    return drawn;
}

void FramePasses::Idle() {
    depth_pass.Idle();
}

void FramePasses::CoreStopped() {
    depth_pass.Forget(); // the next game's first depth frame eases in from flat
    zbuffer_ease = 0.0f;
    zbuffer_was_on = false;
    post.Idle();         // PSXR shaders: the same
    super_res.Idle();    // PSXR super resolution: the same, and its history starts again
}

void FramePasses::ResetHistory() {
    super_res.ResetHistory();
}

} // namespace PSXR::VR
