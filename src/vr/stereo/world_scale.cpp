// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/stereo/world_scale.h"

#include <atomic>
#include <cmath>
#include <mutex>

#include "frame_xr/immersive_layout.h"
#include "frame_xr/immersive_names.h"
#include "vr/settings_keys.h"

namespace PSXR::VR::WorldScale {

namespace {

namespace L = FrameXr::Immersive::Layout;

std::mutex g_mutex;
L::RatioRamp g_ramp{1.3862944f}; // ln 4, Azahar's full_distance
std::atomic<float> g_now{0.0f};
std::atomic<float> g_target{0.0f};

} // namespace

float Setting(const SettingsStore& settings, const std::string& game) {
    const double global = settings.GetDouble(Keys::kWorldScale, Keys::kWorldScaleDefault);
    const double v =
        game.empty() ? global : settings.GetDouble(PerGameKey(Keys::kWorldScale, game), global);
    return FrameXr::Immersive::Names::ClampWorldScale(static_cast<float>(v));
}

float Ease(float target, int64_t now_ns) {
    std::scoped_lock lock{g_mutex};
    const float clamped = FrameXr::Immersive::Names::ClampWorldScale(target);
    const float v = g_ramp.Update(clamped, now_ns / 1'000'000);
    g_target.store(clamped, std::memory_order_relaxed);
    if (v > 0.0f) {
        g_now.store(v, std::memory_order_relaxed);
    }
    return v;
}

void Reset() {
    std::scoped_lock lock{g_mutex};
    g_ramp.Reset();
    g_now.store(0.0f, std::memory_order_relaxed);
    g_target.store(0.0f, std::memory_order_relaxed);
}

float Target() {
    return g_target.load(std::memory_order_relaxed);
}

float Now() {
    return g_now.load(std::memory_order_relaxed);
}

} // namespace PSXR::VR::WorldScale
