// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR: Eye-Tracked Convergence, Azahar VR's (src/video_core/vr_gaze.h, vr_depth_shift.h
// EyeConvergenceEase, vk_depth_shift.cpp EyeTrackedConvRect and Convergence, c00087c07): what the
// eyes look at goes to the depth of the screen, eased.
//
// The XR thread publishes where the gaze meets the screen (foveation_xr.cpp). The core's thread
// reads the 3D there a frame or two late (gaze_probe.h) and follows it (Follower):
//   Z-Buffer 3D: the depth around the gaze, as Azahar's probe. The result is the shift map's
//     convergence depth (depth_shift_info.glsl extra.w) in place of the picture's middle.
//   Geometry 3D: the cores draw the eyes and hand over no depth, so the shift between the two
//     eyes' pictures there is measured. The result is the core's own convergence option
//     (<prefix>_stereo_convergence), sent each frame it changes (stereo_screen.cpp Poll).
// The player's Convergence is where it rests: nothing looked at for kLostSeconds, the menu open,
// the row off. Off and at rest nothing here runs but one atomic read a frame.
//
// The gaze stays in memory: never logged, never in a file. No OpenXR or Vulkan here.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace PSXR::VR::EyeConvergence {

/// Eye Convergence Speed's range and default (vr_eye_convergence_speed).
inline constexpr int kMinSpeed = 5, kMaxSpeed = 100, kDefaultSpeed = 25;
/// The probe's half size round the gaze, a share of the picture. Azahar's is 0.15 (a 30 % box): what
/// is looked at then shares it with what is behind it and stops short of the screen (a face a
/// tenth of the picture wide in Final Fantasy III kept all of its 0.4 % between the eyes).
inline constexpr float kProbeHalf = 0.06f;
/// The gaze gone for this long is lost; a blink is shorter and changes nothing.
inline constexpr float kLostSeconds = 0.3f;
/// Probes in a row with nothing to converge on (sky, one flat colour) before it lets go (Azahar's).
inline constexpr int kEmptyProbes = 30;
/// Geometry 3D's match can be wrong for a picture or two (a fade, a logo spinning): another target
/// this far away counts once this many probes in a row agree on it.
inline constexpr float kNewTarget = 10.0f;
inline constexpr int kAgreeing = 4;

/// Azahar's: the slider (5..100 %) as the part of the way left covered each picture.
constexpr float Ease(int speed_pct) {
    const float t = static_cast<float>(std::clamp(speed_pct, kMinSpeed, kMaxSpeed)) / 100.0f;
    return 0.01f + t * t * 0.24f;
}
/// Ease over `dt` seconds: Azahar's number is a picture's at 60 a second, and a 30 fps game
/// follows as fast.
inline float EaseOver(int speed_pct, float dt) {
    return 1.0f - std::pow(1.0f - Ease(speed_pct), std::clamp(dt * 60.0f, 0.25f, 6.0f));
}

/// Azahar's ProbeRectFor: a box of half size `half` round (u, v), kept inside 0..1: x0, y0, x1, y1.
inline void ProbeRect(float u, float v, float half, float out[4]) {
    const float cu = std::clamp(u, half, 1.0f - half), cv = std::clamp(v, half, 1.0f - half);
    out[0] = cu - half;
    out[1] = cv - half;
    out[2] = cu + half;
    out[3] = cv + half;
}

// ---- Between the threads ----

/// Where the eyes meet the game's screen, 0..1, v down.
struct GazePoint {
    bool valid = false;
    float u = 0.5f, v = 0.5f;
};
void PublishGaze(const GazePoint& gaze);
GazePoint Gaze();

/// The runtime offers eye tracking (the last session's): the rows show (Azahar's Gaze::g_available).
void SetOffered(bool offered);
bool Offered();

/// The rows, as the running game has them (stereo_screen.cpp).
struct Rows {
    bool on = false;
    int speed = kDefaultSpeed;
};
void SetRows(const Rows& rows);
Rows GetRows();
/// The row is on and the runtime has eye tracking (the XR thread then asks for the gaze).
bool On();

/// How the running core's convergence option moves the eyes' pictures in Geometry 3D.
struct Geometry {
    enum class Kind {
        None,   ///< no option that can change each frame
        Offset, ///< PS1, PSP: both pictures move sideways, 1.5 % of the width each at 100
        /// PS2: from the player's value up, the depth at the screen as its option has it, halved at
        /// each +100. Below it the world moves nearer as it is, the farthest point to the screen at
        /// 100 under: the option's own doubling blew the near things up (Dragon Quest VIII's hero
        /// 14 % of the picture apart while the eyes were on a roof).
        Depth,
    };
    Kind kind = Kind::None;
    float rest = 0.0f;       ///< the player's Convergence
    float far_shift = 0.02f; ///< Depth: how far apart the eyes' far points are, a share of the width
    float most = 100.0f;     ///< Offset: beyond it a far point's eyes are wider apart than the eyes
};
void SetGeometry(const Geometry& geometry);
Geometry GetGeometry();
/// The convergence option while it follows the eyes; none at rest (the player's own).
void SetLive(std::optional<float> convergence);
std::optional<float> Live();

// ---- Maths (the core's thread) ----

/// The convergence at which a thing now `disparity` apart between the eyes (right minus left, a
/// share of the picture's width) at convergence `now` would be 0 apart.
float ZeroAt(const Geometry& g, float now, float disparity);

/// How far apart that thing would be at convergence `then`.
float ApartAt(const Geometry& g, float now, float disparity, float then);
/// Closer to 0 than this is there (a share of the width: a third of a pixel of 1600).
inline constexpr float kThere = 0.0002f;

/// The game's 2D: the cores don't move it with the convergence (HUD Depth places it), so chasing its
/// shift would carry the 3D off to the end of the option. One whose shift stays the same while the
/// convergence moves is 2D, and is let go until the shift is another.
class FlatThing {
public:
    /// Each match found: at convergence `now`, `disparity` apart, looked at at (u, v).
    bool Check(const Geometry& g, float now, float disparity, float u, float v);

private:
    static constexpr float kSame = 0.0004f, kMoved = 0.0015f, kElsewhere = 0.05f;
    static constexpr int kTimes = 6; ///< the pictures can be a few behind the convergence
    bool based = false, flat = false;
    int times = 0;
    float base_convergence = 0.0f, base_apart = 0.0f, base_u = 0.0f, base_v = 0.0f;
};

/// The disparity candidates of the match probe: kMatchSteps of them over +-kMatchRange of the width.
inline constexpr int kMatchSteps = 129;
inline constexpr float kMatchRange = 0.08f;
constexpr float MatchDisparity(float step) {
    return (step / static_cast<float>(kMatchSteps - 1) * 2.0f - 1.0f) * kMatchRange;
}
/// The best of the candidates' costs (mean colour difference), between steps. False: nothing to
/// go by (one flat colour, a pattern that fits in several places).
bool BestMatch(const float cost[kMatchSteps], float contrast, float* disparity);

/// What a probe that finished found.
struct Probe {
    bool depth = false; ///< Z-Buffer 3D's, else Geometry 3D's
    bool gazed = false; ///< taken where the eyes looked (else only `rest` is new)
    bool found = false; ///< there was something at the gaze
    bool flat = false;  ///< the game's 2D (FlatThing): it lets go at once
    float value = 0.0f; ///< depth: the convergence depth there; else ZeroAt
    float rest = 0.0f;  ///< depth: the convergence depth of the picture's middle, 0 none
};

/// One a session, the core's thread: a call of Step for each of the core's pictures.
class Follower {
public:
    enum class Mode { None, Depth, Geometry };

    /// `gaze`: the eyes are on the screen now. `probe`: one that finished since the last call.
    void Step(Mode mode, bool on, bool gaze, float dt, int speed, const Geometry& geometry,
              const Probe* probe);
    /// Z-Buffer 3D's convergence depth; 0 at rest (the shift map works out the middle's itself).
    float DepthValue() const { return depth; }
    /// Geometry 3D's convergence; none at rest.
    std::optional<float> GeometryValue() const;
    bool AtRest() const { return depth <= 0.0f && !geometry_on; }
    /// Following the eyes now (not on its way back).
    bool Following() const { return following; }
    void Reset();

private:
    Mode mode = Mode::None;
    bool following = false;
    float lost = kLostSeconds; ///< seconds since the eyes were last on the screen
    int empty = 0;            ///< probes in a row with nothing there
    int agreeing = 0;         ///< probes in a row that found `candidate`
    float candidate = 0.0f;
    bool have_target = false;
    float target = 0.0f;
    float depth = 0.0f, depth_rest = 0.0f;
    bool geometry_on = false;
    float geometry_value = 0.0f;
};

} // namespace PSXR::VR::EyeConvergence
