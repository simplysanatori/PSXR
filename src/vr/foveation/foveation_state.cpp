// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR foveation: the shared answer and the gaze maths (foveation_state.h).

#include "vr/foveation/foveation_state.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace PSXR::VR::Foveation {
namespace {
std::atomic<bool> s_device_can{false};
std::mutex s_mutex;
Answer s_latest;
} // namespace

void SetDeviceCanFoveate(bool can) {
    s_device_can.store(can, std::memory_order_relaxed);
}

bool DeviceCanFoveate() {
    return s_device_can.load(std::memory_order_relaxed);
}

void Publish(const Answer& answer) {
    std::scoped_lock lock{s_mutex};
    const uint64_t serial = s_latest.serial + 1;
    s_latest = answer;
    s_latest.serial = serial;
}

Answer Latest() {
    std::scoped_lock lock{s_mutex};
    return s_latest;
}

Vec3 Rotate(const Quat& q, const Vec3& v) {
    // v + 2w(q x v) + 2 q x (q x v)
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t{2.0f * (u.y * v.z - u.z * v.y), 2.0f * (u.z * v.x - u.x * v.z),
                 2.0f * (u.x * v.y - u.y * v.x)};
    return {v.x + q.w * t.x + (u.y * t.z - u.z * t.y), v.y + q.w * t.y + (u.z * t.x - u.x * t.z),
            v.z + q.w * t.z + (u.x * t.y - u.y * t.x)};
}

Quat Conjugate(const Quat& q) {
    return {-q.x, -q.y, -q.z, q.w};
}

bool QuadPoint(const Vec3& origin, const Vec3& dir, const Vec3& pose_pos, const Quat& pose_rot,
               float width, float height, float& u, float& v) {
    if (width <= 0.0f || height <= 0.0f) {
        return false;
    }
    // In the quad's own space: its plane is z = 0.
    const Quat inv = Conjugate(pose_rot);
    const Vec3 o = Rotate(inv, {origin.x - pose_pos.x, origin.y - pose_pos.y, origin.z - pose_pos.z});
    const Vec3 d = Rotate(inv, dir);
    if (std::fabs(d.z) < 1e-6f) {
        return false;
    }
    const float t = -o.z / d.z;
    if (!(t > 0.0f) || !std::isfinite(t)) {
        return false;
    }
    const float x = o.x + t * d.x;
    const float y = o.y + t * d.y;
    u = 0.5f + x / width;
    v = 0.5f - y / height;
    return std::isfinite(u) && std::isfinite(v);
}

bool ProjectionPoint(const Vec3& dir_in_eye, const float fov_tan[4], float& u, float& v) {
    if (dir_in_eye.z > -1e-4f) {
        return false;
    }
    const float l = fov_tan[0], r = fov_tan[1], up = fov_tan[2], down = fov_tan[3];
    if (l + r <= 0.0f || up + down <= 0.0f) {
        return false;
    }
    const float tx = dir_in_eye.x / -dir_in_eye.z;
    const float ty = dir_in_eye.y / -dir_in_eye.z;
    u = (tx + l) / (l + r);
    v = (up - ty) / (up + down);
    return std::isfinite(u) && std::isfinite(v);
}

void Smoother::Step(float& u, float& v, int eye) {
    eye = eye ? 1 : 0;
    u = std::clamp(u, -0.1f, 1.1f);
    v = std::clamp(v, -0.1f, 1.1f);
    if (valid[eye]) { // Azahar's exponential smoothing (vr_gaze.h Publish)
        constexpr float kKeep = 0.5f;
        u = kKeep * last_u[eye] + (1.0f - kKeep) * u;
        v = kKeep * last_v[eye] + (1.0f - kKeep) * v;
    }
    last_u[eye] = u;
    last_v[eye] = v;
    valid[eye] = true;
}

} // namespace PSXR::VR::Foveation
