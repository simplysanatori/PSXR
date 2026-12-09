// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR super resolution: the session's side of the Super Resolution rows (vr/session.h
// Runtime::UpscaleFrame). On its own here so session.cpp only has the hook.

#include <chrono>
#include <cmath>

#include "vr/log.h"
#include "vr/session.h"
#include "vr/settings_keys.h"

namespace PSXR::VR {

// The rows' values: the game's own, else the global ones. ShadeFrame has already left out a
// tracked frame and Immersive (Super Resolution is a screen pass, like the Shader).
bool Runtime::UpscaleFrame(const CoreFrame& in, const std::string& game, CoreFrame* out) {
    SettingsStore* settings = options.settings;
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
            VR_LOG_INFO("super resolution: %s %ux%u -> %ux%u per eye (%s), GPU %.3f ms a frame",
                        Post::SuperResLabel(params.mode), in.eye_rect[0].width,
                        in.eye_rect[0].height, out->eye_rect[0].width, out->eye_rect[0].height,
                        in.stereo ? "stereo" : "mono", ms);
        }
    }
    return drawn;
}

} // namespace PSXR::VR
