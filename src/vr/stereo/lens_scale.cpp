// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/stereo/lens_scale.h"

#include <algorithm>
#include <cmath>
#include <mutex>

#include "frame_xr/immersive_layout.h"
#include "vr/settings_keys.h"

namespace PSXR::VR::LensScale {

namespace {

namespace L = FrameXr::Immersive::Layout;

std::mutex g_mutex;
L::RatioRamp g_ramp[2]{L::RatioRamp{1.3862944f}, L::RatioRamp{1.3862944f}}; // as World Scale's
float g_now[2]{};

} // namespace

Size Setting(const SettingsStore& settings, const std::string& game) {
    const auto number = [&](const char* key, double fallback) {
        const double v = DoubleFor(settings, game, key, fallback);
        return std::isfinite(v) ? v : fallback;
    };
    const auto percent = [&](const char* key) {
        return L::ScalePercent(static_cast<int>(std::lround(std::clamp(number(key, 0.0), -100.0, 100.0))));
    };
    Size s;
    s.size = std::clamp(static_cast<float>(number(Keys::kImmersiveSize, Keys::kImmersiveSizeDefault)),
                        L::kMinSize, L::kMaxSize);
    s.across = percent(Keys::kImmersiveScaleX);
    s.up = percent(Keys::kImmersiveScaleY);
    return s;
}

void Ease(const Size& target, int64_t now_ns) {
    const float want[2] = {target.size * L::ScaleFactor(target.across),
                           target.size * L::ScaleFactor(target.up)};
    std::scoped_lock lock{g_mutex};
    for (int i = 0; i < 2; i++) {
        if (const float v = g_ramp[i].Update(want[i], now_ns / 1'000'000); v > 0.0f) {
            g_now[i] = v;
        }
    }
}

void Reset() {
    std::scoped_lock lock{g_mutex};
    for (int i = 0; i < 2; i++) {
        g_ramp[i].Reset();
        g_now[i] = 0.0f;
    }
}

bool Now(float out[2]) {
    std::scoped_lock lock{g_mutex};
    if (!(g_now[0] > 0.0f && g_now[1] > 0.0f)) {
        return false;
    }
    out[0] = g_now[0];
    out[1] = g_now[1];
    return true;
}

} // namespace PSXR::VR::LensScale
