// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR: copied from Azahar VR src/frame_xr/vis/beam.h (sr-fix 4d7449145).

// AzaharFrame
// The pointer beams and when the controllers count as idle. A beam is a quad of pre-drawn art
// (Moonlight XR's: a soft line, faded at both ends) laid along the ray and turned to the head;
// SteamVR has no colour scale for layers, so the art holds kBeamLevels copies at falling
// strength side by side and a fade picks one by its image rectangle. Nothing here is drawn per
// frame, so beams cost no GPU work in a game. No OpenXR or Vulkan here (unit tested).

#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "frame_xr/input/geometry.h"
#include "frame_xr/input/input_frame.h"

namespace FrameXr::Vis {

constexpr int kBeamLevels = 8;
constexpr int kBeamTexWidth = 16; ///< one level
constexpr int kBeamTexHeight = 256;

/// The art: kBeamLevels columns of kBeamTexWidth x kBeamTexHeight, level 0 at full strength,
/// premultiplied RGBA8 (white, or `rgb` 0xRRGGBB), rows top down. The beam runs along the rows.
std::vector<uint8_t> BeamArt(uint32_t rgb = 0xFFFFFF);

/// AzaharFrame kiugyro: Light Gun's laser sight: the beam in red (a second copy of the art in the
/// atlas: SteamVR has no layer colour scale) and a small red dot where the ray hits the top
/// screen, which is where Light Gun steers the game's reticle. Drawn instead of the white beam
/// only while Light Gun has the reticle (Input::LaserSight); nothing more is drawn per frame.
constexpr uint32_t kLaserRgb = 0xFF2A1A;
constexpr int kLaserDotPixels = 32;
/// The dot's art: kLaserDotPixels square, premultiplied RGBA8: a red disc, soft rim, a lighter
/// core so it reads over red scenery.
std::vector<uint8_t> LaserDotArt();
/// The dot's size (metres) at `distance` from the eye: half the pointer dot's (0.01 m + 0.003 m
/// a metre), so it marks the point without covering the game's reticle.
constexpr float LaserDotSize(float distance_m) {
    return 0.005f + 0.0015f * (distance_m > 0.0f ? distance_m : 0.0f);
}

/// AzaharFrame kiuaim2: Check Aim's target (one at a time, over the top screen where the reticle
/// should go): kAimTargetPixels square, premultiplied RGBA8, an amber ring with a dark rim and a
/// dot in its middle, so it reads over any scenery and its centre is exact.
constexpr uint32_t kAimTargetRgb = 0xFFC400;
constexpr int kAimTargetPixels = 48;
std::vector<uint8_t> AimTargetArt();
/// Its size (metres) on a top screen `screen_width_m` wide: kAimTargetGamePx of the game's 400.
constexpr float kAimTargetGamePx = 20.0f;
constexpr float AimTargetSize(float screen_width_m) {
    return screen_width_m * kAimTargetGamePx / 400.0f;
}

/// The art level for a strength 0..1 (no level for 0).
std::optional<int> BeamLevel(float strength);

/// A beam quad: centred between its ends, its +Y along the beam, facing the head.
struct BeamQuad {
    Input::Posef pose;
    float width = 0.0f;
    float length = 0.0f;
};

/// The quad for a beam from `start` to `end`, or none when too short or behind the head. The
/// part nearer than kBeamClipAhead in front of the head is cut (Moonlight XR's beam-streak fix:
/// a beam into or behind the eyes is drawn as a white streak across the view).
constexpr float kBeamClipAhead = 0.05f;
std::optional<BeamQuad> PlaceBeam(const Input::Vec3f& start, const Input::Vec3f& end,
                                  const Input::Posef& head, float width);

/// One controller's activity: when it last moved or was used, its fades, and the last pose it
/// was tracked at (kept a moment through a short loss of tracking).
class HandActivity {
public:
    /// Still this long: the beam fades. Still this long: the model goes too (put down).
    static constexpr int64_t kBeamIdleNs = 4'000'000'000;
    static constexpr int64_t kModelIdleNs = 30'000'000'000;
    /// A tracking loss shorter than this keeps the last pose.
    static constexpr int64_t kHoldNs = 250'000'000;

    /// Each frame. `used`: a button, trigger, grip or stick of this hand is in use.
    void Update(int64_t now_ns, const Input::HandInput& hand, bool used);

    /// Tracked now, or lost for less than kHoldNs.
    bool Tracked() const {
        return tracked;
    }
    const Input::Posef& Pose() const {
        return pose;
    }
    /// AzaharFrame ctrlglitch: the pose a refresh later (HandInput::aim_ahead, else Pose()), for
    /// the models: their image is drawn now and on view from the next refresh.
    const Input::Posef& PoseAhead() const {
        return ahead;
    }
    /// 0..1, eased in and out.
    float Beam() const {
        return beam;
    }
    float Model() const {
        return model;
    }

private:
    bool tracked = false;
    bool ever = false;
    int64_t last_seen = 0;
    int64_t last_active = 0;
    int64_t last_time = 0;
    Input::Posef pose{};
    Input::Posef ahead{}; ///< AzaharFrame ctrlglitch
    Input::Posef anchor{};
    float beam = 0.0f;
    float model = 0.0f;
};

} // namespace FrameXr::Vis
