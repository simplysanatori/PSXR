// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include "vr/stereo/eye_convergence.h"

#include <atomic>
#include <bit>
#include <limits>
#include <mutex>

#include "vr/stereo/vr_depth_shift.h"

namespace PSXR::VR::EyeConvergence {

namespace {

/// u and v in one word, so a reader never has one of each; all ones: no gaze.
constexpr uint64_t kNoGaze = ~uint64_t{0};
std::atomic<uint64_t> g_gaze{kNoGaze};
std::atomic<bool> g_offered{false};
std::atomic<bool> g_on{false};
std::atomic<int> g_speed{kDefaultSpeed};
std::atomic<float> g_live{std::numeric_limits<float>::quiet_NaN()};
std::mutex g_geometry_mutex;
Geometry g_geometry;

/// Near enough to the resting value to hand over without a step anyone sees.
constexpr float kDepthRest = 0.01f;    // of the depth: 1 % of a shift, 0.2 pixels
constexpr float kGeometryRest = 0.6f;  // of the option's 200 steps

} // namespace

void PublishGaze(const GazePoint& gaze) {
    uint64_t word = kNoGaze;
    if (gaze.valid && std::isfinite(gaze.u) && std::isfinite(gaze.v)) {
        word = (uint64_t{std::bit_cast<uint32_t>(gaze.u)} << 32) | std::bit_cast<uint32_t>(gaze.v);
    }
    g_gaze.store(word, std::memory_order_relaxed);
}

GazePoint Gaze() {
    const uint64_t word = g_gaze.load(std::memory_order_relaxed);
    if (word == kNoGaze) {
        return {};
    }
    return {true, std::bit_cast<float>(static_cast<uint32_t>(word >> 32)),
            std::bit_cast<float>(static_cast<uint32_t>(word))};
}

void SetOffered(bool offered) {
    g_offered.store(offered, std::memory_order_relaxed);
}
bool Offered() {
    return g_offered.load(std::memory_order_relaxed);
}

void SetRows(const Rows& rows) {
    g_speed.store(std::clamp(rows.speed, kMinSpeed, kMaxSpeed), std::memory_order_relaxed);
    g_on.store(rows.on, std::memory_order_relaxed);
}
Rows GetRows() {
    return {On(), g_speed.load(std::memory_order_relaxed)};
}
bool On() {
    return g_on.load(std::memory_order_relaxed) && Offered();
}

void SetGeometry(const Geometry& geometry) {
    std::scoped_lock lock{g_geometry_mutex};
    g_geometry = geometry;
}
Geometry GetGeometry() {
    std::scoped_lock lock{g_geometry_mutex};
    return g_geometry;
}

void SetLive(std::optional<float> convergence) {
    g_live.store(convergence.value_or(std::numeric_limits<float>::quiet_NaN()),
                 std::memory_order_relaxed);
}
std::optional<float> Live() {
    const float v = g_live.load(std::memory_order_relaxed);
    return std::isfinite(v) ? std::optional<float>{v} : std::nullopt;
}

namespace {

/// Geometry::Kind::Depth's two parts at a convergence: apart = far_shift * (1 - n * factor - nearer),
/// n the thing's nearness (tfx.glsl; PsxrVrHost.cpp set_live and GSRendererHW.cpp make them).
struct DepthParts {
    float factor, nearer;
};
DepthParts PartsAt(const Geometry& g, float convergence) {
    return {std::exp2(-std::max(convergence, g.rest) / 50.0f),
            std::max(g.rest - convergence, 0.0f) / 100.0f};
}
float Nearness(const Geometry& g, float now, float disparity) {
    const DepthParts at = PartsAt(g, now);
    return (1.0f - at.nearer - disparity / std::max(g.far_shift, 1e-4f)) / at.factor;
}

} // namespace

float ZeroAt(const Geometry& g, float now, float disparity) {
    if (g.kind == Geometry::Kind::Depth) {
        const float n = std::clamp(Nearness(g, now, disparity), 0.0f, 1.0e4f);
        const float behind = 1.0f - n * PartsAt(g, g.rest).factor; // at rest: 1 the farthest point
        return behind >= 0.0f ? g.rest - 100.0f * behind : 50.0f * std::log2(n);
    }
    return now - disparity / (2.0f * DepthShift::kMaxConvergencePerEye) * 100.0f;
}

float ApartAt(const Geometry& g, float now, float disparity, float then) {
    if (g.kind == Geometry::Kind::Depth) {
        const DepthParts at = PartsAt(g, then);
        return g.far_shift * (1.0f - Nearness(g, now, disparity) * at.factor - at.nearer);
    }
    return disparity + (then - now) / 100.0f * 2.0f * DepthShift::kMaxConvergencePerEye;
}

bool FlatThing::Check(const Geometry& g, float now, float disparity, float u, float v) {
    const bool same = based && std::abs(disparity - base_apart) <= kSame;
    if (same && flat) {
        return true;
    }
    if (!same || std::abs(u - base_u) > kElsewhere || std::abs(v - base_v) > kElsewhere) {
        based = true;
        flat = false;
        times = 0;
        base_convergence = now;
        base_apart = disparity;
        base_u = u;
        base_v = v;
        return false;
    }
    if (std::abs(ApartAt(g, base_convergence, base_apart, now) - base_apart) >= kMoved) {
        flat = ++times >= kTimes;
    }
    return flat;
}

bool BestMatch(const float cost[kMatchSteps], float contrast, float* disparity) {
    constexpr float kContrast = 0.012f; // of full colour: less is sky or a plain wall
    if (!(contrast > kContrast)) {
        return false;
    }
    int best = -1;
    float sum = 0.0f;
    int n = 0;
    for (int i = 0; i < kMatchSteps; i++) {
        if (!std::isfinite(cost[i]) || cost[i] < 0.0f) {
            continue; // off the picture
        }
        sum += cost[i];
        n++;
        if (best < 0 || cost[i] < cost[best]) {
            best = i;
        }
    }
    if (best <= 0 || best >= kMatchSteps - 1 || n < kMatchSteps / 2) {
        return false;
    }
    // Clearly better than the rest, and than any other place it fits.
    if (cost[best] > 0.6f * sum / static_cast<float>(n)) {
        return false;
    }
    int lo = best, hi = best;
    while (lo > 0 && cost[lo - 1] >= cost[lo]) {
        lo--;
    }
    while (hi < kMatchSteps - 1 && cost[hi + 1] >= cost[hi]) {
        hi++;
    }
    for (int i = 0; i < kMatchSteps; i++) {
        if ((i < lo || i > hi) && cost[i] >= 0.0f && cost[i] < 1.15f * cost[best] + 0.002f) {
            return false;
        }
    }
    const float a = cost[best - 1], b = cost[best], c = cost[best + 1];
    float at = static_cast<float>(best);
    if (a >= 0.0f && c >= 0.0f && a - 2.0f * b + c > 1e-6f) {
        at += std::clamp(0.5f * (a - c) / (a - 2.0f * b + c), -0.5f, 0.5f);
    }
    *disparity = MatchDisparity(at);
    return true;
}

std::optional<float> Follower::GeometryValue() const {
    return geometry_on ? std::optional<float>{geometry_value} : std::nullopt;
}

void Follower::Reset() {
    *this = {};
}

void Follower::Step(Mode mode_now, bool on, bool gaze, float dt, int speed, const Geometry& geometry,
                    const Probe* probe) {
    if (mode_now != mode) { // another kind of 3D: its own value starts at rest
        Reset();
        mode = mode_now;
    }
    if (mode == Mode::None) {
        return;
    }
    lost = gaze ? 0.0f : std::min(lost + dt, kLostSeconds);
    following = on && lost < kLostSeconds;
    if (!following) {
        have_target = false;
        empty = agreeing = 0;
    }
    if (probe && probe->depth == (mode == Mode::Depth)) {
        if (probe->depth) {
            depth_rest = probe->rest;
        }
        if (following && probe->gazed) {
            if (probe->found) {
                empty = 0;
                const float v = probe->value;
                if (probe->depth || (have_target && std::abs(v - target) <= kNewTarget)) {
                    agreeing = kAgreeing;
                } else {
                    agreeing = agreeing > 0 && std::abs(v - candidate) <= kNewTarget ? agreeing + 1 : 1;
                }
                candidate = v;
                if (agreeing >= kAgreeing) {
                    target = v;
                    have_target = true;
                }
            } else if (probe->flat || ++empty >= kEmptyProbes) {
                empty = kEmptyProbes; // nothing there: back to rest
                agreeing = 0;
                have_target = false;
            } else {
                agreeing = std::max(agreeing - 1, 0); // stray matches between empty ones don't add up
            }
        }
    }
    const float k = EaseOver(speed, std::max(dt, 0.0f));
    if (mode == Mode::Depth) {
        if (have_target && target > 0.0f) {
            if (depth <= 0.0f) { // from where the shift map has it now
                depth = depth_rest > 0.0f ? depth_rest : target;
            }
            depth += (target - depth) * k;
        } else if (depth > 0.0f && (!following || empty >= kEmptyProbes)) {
            depth += (depth_rest - depth) * k;
            if (depth_rest <= 0.0f || std::abs(depth - depth_rest) <= kDepthRest * depth_rest) {
                depth = 0.0f;
            }
        }
        return;
    }
    const float most = std::max(std::min(geometry.most, 100.0f), geometry.rest);
    if (have_target) {
        if (!geometry_on) {
            geometry_on = true;
            geometry_value = geometry.rest;
        }
        // The player's Convergence stays on top, as Azahar's moves the whole picture.
        const float least = geometry.kind == Geometry::Kind::Depth ? geometry.rest - 100.0f : -100.0f;
        geometry_value += (std::clamp(target + geometry.rest, least, most) - geometry_value) * k;
    } else if (geometry_on && (!following || empty >= kEmptyProbes)) {
        geometry_value += (geometry.rest - geometry_value) * k;
        geometry_on = std::abs(geometry_value - geometry.rest) > kGeometryRest;
    }
}

} // namespace PSXR::VR::EyeConvergence
