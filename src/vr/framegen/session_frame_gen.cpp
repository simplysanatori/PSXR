// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen: the session's side of the Frame Generation rows (vr/session.h
// Runtime::GenerateFrames). On its own here so session.cpp only has the hook.

#include <chrono>
#include <cmath>

#include "vr/session.h"
#include "vr/settings_keys.h"
#include "vr/xr_pacer.h"

namespace PSXR::VR {

int Runtime::GenerateFrames(const CoreFrame& in, FrameGen::Output out[FrameGen::kMaxOutputs]) {
    SettingsStore* settings = options.settings;
    if (!settings) {
        return 0;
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
    uint32_t mode = static_cast<uint32_t>(
        std::max(0L, std::lround(value(Keys::kFrameGen, Keys::kFrameGenDefault))));
    // A tracked frame (drawn for the head's pose, shown as a projection layer) and Immersive are
    // left as they are: a made-up frame would be for a pose the head has left.
    if (in.tracked || static_cast<int>(value(Keys::kDisplay, Keys::kDisplayStereoScreen)) ==
                          Keys::kDisplayImmersive) {
        mode = 0;
    }
    const uint32_t flow = static_cast<uint32_t>(
        std::lround(value(Keys::kFrameGenFlow, Keys::kFrameGenFlowDefault)));
    // How many different pictures a second the headset shows: its rate, or half of it at 120 Hz,
    // where the pacing gate keeps each picture up for two refreshes (vr/pacing.h).
    const int64_t period = period_ns.load();
    float unique_hz = period > 0 ? static_cast<float>(1e9 / static_cast<double>(period)) : 0.0f;
    if (XrPacer::EvenCadencePeriod(period)) {
        unique_hz *= 0.5f;
    }
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    return frame_gen.Process(in, now, mode, flow, unique_hz, out);
}

} // namespace PSXR::VR
