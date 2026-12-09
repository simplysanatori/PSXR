// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: Screen Curve's maths from Azahar VR src/frame_xr/input/screen_rig.{h,cpp}
// (CurveRadius, CylinderFor, kCurveStepsDeg, kMaxCurveDeg) and the quaternion rotate of
// input/geometry.cpp (b10dbbfca), on OpenXR's own pose types; the screen's default place from
// app.cpp DefaultScreenPlacement / NormalTopSize. No OpenXR calls.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "vr/xr_includes.h"

namespace PSXR::VR::Screen {

inline constexpr float kDegToRad = 3.14159265358979f / 180.0f;

// ---- AzaharFrame curve: Screen Curve ------------------------------------------------------
//
// The screen can be a cylinder layer (XR_KHR_composition_layer_cylinder) instead of a quad, bent
// about a vertical axis (its own +Y) so the sides come towards you. The setting is the angle the
// screen's width spans: its radius is width / angle, so the arc is as long as the flat screen was
// wide and the picture keeps its shape and size. A cylinder layer's middle is at its pose's -Z,
// `radius` away: the pose is the screen's own, moved `radius` towards the viewer (CylinderFor),
// so the screen's place and size stay as they are for the flat screen.

/// The steps of the setting, in degrees (0 = flat): Off, 15, 30, 45, 60, 75, 90.
inline constexpr std::array<uint32_t, 7> kCurveStepsDeg{0, 15, 30, 45, 60, 75, 90};
/// Never bent further than this (a value typed into the config).
inline constexpr uint32_t kMaxCurveDeg = 180;

/// The radius that bends a screen `width` wide by `deg` degrees (arc length = width); 0 = flat.
inline float CurveRadius(float width, uint32_t deg) {
    deg = std::min(deg, kMaxCurveDeg);
    if (deg == 0 || !(width > 0.0f)) {
        return 0.0f;
    }
    return width / (static_cast<float>(deg) * kDegToRad);
}

inline XrVector3f Rotate(const XrQuaternionf& q, const XrVector3f& v) {
    // v + 2w(q x v) + 2 q x (q x v)
    const XrVector3f u{q.x, q.y, q.z};
    const auto cross = [](const XrVector3f& a, const XrVector3f& b) {
        return XrVector3f{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const XrVector3f t1 = cross(u, v);
    const XrVector3f t2 = cross(u, t1);
    return {v.x + 2.0f * (q.w * t1.x + t2.x), v.y + 2.0f * (q.w * t1.y + t2.y),
            v.z + 2.0f * (q.w * t1.z + t2.z)};
}

/// What a cylinder layer needs to show a screen of this size bent with this radius.
struct Cylinder {
    XrPosef pose{};
    float radius = 0.0f;
    float central_angle = 0.0f; ///< radians: width / radius
    float aspect_ratio = 1.0f;  ///< width / height of the arc, as the flat screen
};

inline Cylinder CylinderFor(const XrPosef& screen, float width, float height, float radius) {
    Cylinder c;
    c.radius = radius;
    c.pose.orientation = screen.orientation;
    const XrVector3f back = Rotate(screen.orientation, XrVector3f{0.0f, 0.0f, radius});
    c.pose.position = {screen.position.x + back.x, screen.position.y + back.y,
                       screen.position.z + back.z};
    c.central_angle = radius > 0.0f ? width / radius : 0.0f;
    c.aspect_ratio = height > 0.0f ? width / height : 1.0f;
    return c;
}

/// The screen in LOCAL space (which begins at the head): `distance` ahead, `offset_y` above the
/// eyes, facing back at them, `height` metres high and as wide as `aspect` makes it. Azahar's
/// normal top screen is 2 m ahead at eye height, 1 m high.
struct Placement {
    XrPosef pose{};
    XrExtent2Df size{};
};

inline Placement PlaceScreen(float distance, float offset_y, float height, float aspect) {
    Placement p;
    p.pose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
    p.pose.position = {0.0f, offset_y, -std::max(distance, 0.3f)};
    const float h = std::clamp(height, 0.1f, 20.0f);
    p.size = {h * std::clamp(aspect, 0.25f, 4.0f), h};
    return p;
}

} // namespace PSXR::VR::Screen
