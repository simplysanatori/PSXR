// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR host3d: Azahar VR's Z-Buffer 3D maths (src/video_core/vr_depth_shift.h), with the limits of
// src/common/layer_depth.h (Dominant Eye, MaxShift) and src/video_core/vr_hud_spacing.h (HUD Depth,
// Convergence), fix/super-res-stabilise db2951904. Kept as Azahar has them; only the 3DS-only parts
// (display transfer addresses, the rotated top screen's axis, True 3D's mono flag) are left out, and
// the per-eye factors of Dominant Eye are added for the pass (PSXR's, after layer_depth.h EyeShift).
//
// Z-Buffer 3D (Azahar's code name Depth Shift): a core that shows one picture to both eyes hands over
// its depth too; a pass per eye moves each pixel sideways by how far it is (depth_shift_pass.h).
//
// How far: with z/w depth and a far plane well past the near one, 1 - d (d the depth value, 1
// far) grows as 1/w; with reversed depth (0 far) d does. So q = 1/w up to a scale, and a point's
// shift is sep * (1 - q / q_c): 0 at the convergence depth q_c (the greatest q of the middle of the
// picture: the subject at the screen), sep at the far plane and the sky (q = 0), negative (out of
// the screen) nearer, held at kNearLimit * sep. Linear depth (W-buffer, PS1's PGXP w) uses u = eye
// distance instead: 1 - u_c / u.
//
// Each eye gets half the shift, the other way (Dominant Eye: Both Eyes), or the other eye all of it.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace PSXR::VR::DepthShift {

/// The most a pixel moves, per eye, at 100% 3D Depth: a fraction of the picture's width.
/// 2.2% per eye (4.4% total at 100%, 2.2% at 50% default) matches DS 3D pop while staying within
/// comfortable VR disparity limits.
inline constexpr float kMaxShiftPerEye = 0.022f;
/// How far out of the screen a near pixel may come, in shifts (comfort).
inline constexpr float kNearLimit = 1.5f;
/// 3D Depth's range and default (Azahar's factor_3d: 0..100, 50).
inline constexpr int kMaxDepth = 100;
inline constexpr int kDefaultDepth = 50;

/// The shift per eye, in pixels along a picture `width_px` wide, at 3D Depth `depth_pct`.
constexpr float ShiftPixels(uint32_t depth_pct, float width_px) {
    const uint32_t pct = depth_pct > 100u ? 100u : depth_pct;
    return kMaxShiftPerEye * (static_cast<float>(pct) / 100.0f) * width_px;
}

/// True when the depth runs the other way (0 far): the sky was cleared nearer 0 than 1.
constexpr bool Reversed(float clear_depth) {
    return clear_depth < 0.5f;
}

/// q (1/w up to a scale) of a depth value; 0 at the far plane.
constexpr float Nearness(float depth, bool reversed) {
    return reversed ? depth : 1.0f - depth;
}

/// A point's shift in units of the full shift: 1 far, 0 at the convergence depth `q_c`,
/// negative nearer (held at -kNearLimit). With no convergence depth (`q_c` <= 0, the middle all
/// sky) everything is far.
constexpr float ShiftOf(float q, float q_c) {
    if (!(q_c > 0.0f)) {
        return 1.0f;
    }
    return std::clamp(1.0f - q / q_c, -kNearLimit, 1.0f);
}

/// At the near plane (within `tolerance`, the sky's): a flat layer the game draws over the
/// scene (a 2D picture, text). Kept at the screen and left out of the convergence; no 3D point
/// sits exactly there.
constexpr bool IsLayer(float q, float tolerance) {
    return q >= 1.0f - tolerance;
}

/// A pixel's shift (Depth Shift's shader): a layer none, else ShiftOf.
constexpr float PixelShift(float q, float q_c, float tolerance) {
    return IsLayer(q, tolerance) ? 0.0f : ShiftOf(q, q_c);
}

/// W-buffering (linear eye depth, u = z / far, 0 near, 1 far): points at or below this threshold
/// are flat 2D layers at the exact near plane (d = 0), kept at the screen plane.
inline constexpr float kWBufferLayerEps = 1.0e-5f;

/// Linear distance u (0 near, 1 far) of a W-buffered depth value.
constexpr float LinearDepth(float depth, bool reversed) {
    return reversed ? 1.0f - depth : depth;
}

/// True when a W-buffered depth value sits at the exact near plane (a flat 2D layer).
constexpr bool IsLayerW(float u) {
    return u <= kWBufferLayerEps;
}

/// A W-buffered point's stereoscopic shift in units of the full shift: since linear depth u is
/// proportional to eye distance z (not 1/z), pinhole stereo disparity is 1 - u_c / u (0 at
/// convergence u_c, negative nearer clamped to -kNearLimit, approaching +1 toward far/sky).
constexpr float ShiftOfW(float u, float u_c) {
    if (!(u_c > 0.0f) || !(u > kWBufferLayerEps)) {
        return 1.0f;
    }
    return std::clamp(1.0f - u_c / u, -kNearLimit, 1.0f);
}

/// A W-buffered pixel's shift: flat 2D layers stay at 0, otherwise ShiftOfW.
constexpr float PixelShiftW(float u, float u_c) {
    return IsLayerW(u) ? 0.0f : ShiftOfW(u, u_c);
}

/// The convergence depth of samples of the middle of the picture: the nearest that is neither
/// sky (q 0) nor a layer, so the subject sits at the screen and the rest behind it; 0 if none.
template <typename Range>
constexpr float NearestOf(const Range& samples, float tolerance) {
    float best = 0.0f;
    for (const float q : samples) {
        if (q > 0.0f && !IsLayer(q, tolerance)) {
            best = std::max(best, q);
        }
    }
    return best;
}

/// The convergence over frames: eased, so a cut moves the 3D over a few frames; after
/// kEmptyFrames with nothing in the middle (all sky or layers) it lets go (0: all far) instead
/// of keeping the last scene's.
struct ConvergenceEase {
    static constexpr int kEmptyFrames = 30;
    static constexpr float kEase = 0.15f;
    float value = 0.0f;
    int empty = 0;

    /// One probe's result: `q` its convergence depth, `found` false when it had none.
    constexpr float Add(float q, bool found, float ease = kEase) {
        if (!found || !(q > 0.0f)) {
            if (++empty >= kEmptyFrames) {
                value = 0.0f;
            }
            return value;
        }
        empty = 0;
        const float k = std::clamp(ease, 0.005f, 0.5f);
        value = value > 0.0f ? value * (1.0f - k) + q * k : q;
        return value;
    }
};

/// Window Parallax's smoothing: the rest follows the head slowly (sitting off centre leaves no
/// lasting shift), the offset quickly; the result is clamped to one eye's shift.
struct HoloFollow {
    float rest = 0.0f;
    float value = 0.0f;
    bool started = false;
    float Step(float dx_m, float half_ipd_m) {
        if (!started) {
            rest = dx_m;
            started = true;
        }
        rest += (dx_m - rest) * 0.006f;
        const float raw = half_ipd_m > 0.001f ? (dx_m - rest) / half_ipd_m : 0.0f;
        value += (std::clamp(raw, -1.0f, 1.0f) - value) * 0.35f;
        return value;
    }
    void Reset() {
        started = false;
        value = 0.0f;
    }
};

/// Azahar's IPD guard (app.cpp): an eye distance outside 45..85 mm is taken as 64 mm.
constexpr float UsableIpd(float ipd_m) {
    return ipd_m >= 0.045f && ipd_m <= 0.085f ? ipd_m : 0.064f;
}

// ---- layer_depth.h ----

/// The farthest a layer may move on a screen `width_m` wide (IPD / W): on a screen in the headset
/// the eyes' pictures must never be farther apart than the eyes, which would have to turn
/// outwards. 1 (no limit) without a headset, a sliver while the screen's size is not known.
constexpr float MaxShift(float ipd_m, float width_m) {
    return ipd_m > 0.0f && width_m > 0.0f ? std::min(ipd_m / width_m, 1.0f) : 1e-6f;
}

/// Dominant Eye (inspired by PCSX2 Stereoscopic): Both Eyes splits the disparity across both
/// eyes, while Left or Right keeps the chosen eye unshifted for sharp text.
enum class DominantEye : uint32_t {
    Balanced = 0,
    Left = 1,
    Right = 2,
};

/// PSXR: the eye's part of a shift whose disparity (right minus left) is 2 (one shift each way at
/// Both Eyes), as layer_depth.h EyeShift splits it: Both Eyes -1 / +1, Left 0 / +2, Right -2 / 0.
constexpr float EyeFactor(bool right_eye, DominantEye dominant) {
    switch (dominant) {
    case DominantEye::Left:
        return right_eye ? 2.0f : 0.0f;
    case DominantEye::Right:
        return right_eye ? 0.0f : -2.0f;
    case DominantEye::Balanced:
        break;
    }
    return right_eye ? 1.0f : -1.0f;
}

// ---- vr_hud_spacing.h ----

/// Independent HUD Depth range (inspired by PCSX2 Stereoscopic's HUD Depth + 2nd-layer parallax):
/// -50 pushes HUD forward (pop-out), 0 keeps HUD at screen plane, +50 pushes HUD deeper.
inline constexpr int kMinHudDepth = -50;
inline constexpr int kMaxHudDepth = 50;
inline constexpr int kDefaultHudDepth = 0;
/// Maximum horizontal NDC shift at +/-50 (3% of half-screen width per eye: comfortable & crisp).
inline constexpr float kMaxHudDepthNdc = 0.03f;

inline int ClampHudDepth(int depth) {
    return std::clamp(depth, kMinHudDepth, kMaxHudDepth);
}

/// Horizontal clip-space shift for a 2D HUD vertex in `right_eye` (opposite sign in left eye).
/// `second_layer`: optional secondary HUD sub-layer (e.g. text/reticle over dialog box) receives
/// 60% additional popout separation for layered floating UI readability.
inline float HudDepthShiftNdc(int hud_depth, bool right_eye, bool second_layer = false) {
    const int d = ClampHudDepth(hud_depth);
    if (d == 0) {
        return 0.0f;
    }
    const float base = (static_cast<float>(d) / static_cast<float>(kMaxHudDepth)) * kMaxHudDepthNdc;
    const float layered = second_layer ? (base * 1.6f) : base;
    return right_eye ? layered : -layered;
}

/// 3D Convergence (-100..+100): each eye's picture moves sideways by up to this part of its
/// width, the right eye's right for a positive value (the picture farther), the left eye's left.
/// 1.5% each, 3% between the eyes at +/-100 (0.75% each at 50, as before).
inline constexpr int kMaxConvergence = 100;
inline constexpr float kMaxConvergencePerEye = 0.015f;

constexpr int ClampConvergence(int c) {
    return c < -kMaxConvergence ? -kMaxConvergence : c > kMaxConvergence ? kMaxConvergence : c;
}

/// The sideways move of an eye's picture `width` wide (in its units) at 3D Convergence `c`.
inline float ConvergenceOffset(int c, float width, bool right_eye) {
    const float t = static_cast<float>(ClampConvergence(c)) / static_cast<float>(kMaxConvergence);
    const float d = t * kMaxConvergencePerEye * width;
    return right_eye ? d : -d;
}

// ---- vr_see_through.h ----

/// The sky's depth band: a pixel within this of the clear value is sky.
inline constexpr float kSkyBand = 1.0f / 4096.0f;

/// The sky's tolerance for a depth buffer of `depth_bits` (two steps, at least kSkyBand).
constexpr float SkyTolerance(int depth_bits) {
    const double steps = depth_bits >= 24 ? 16777215.0 : 65535.0;
    const float two_steps = static_cast<float>(2.0 / steps);
    return two_steps > kSkyBand ? two_steps : kSkyBand;
}

} // namespace PSXR::VR::DepthShift
