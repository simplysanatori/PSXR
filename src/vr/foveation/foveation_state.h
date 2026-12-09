// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR foveation: where each eye looks in the game's picture, and what the cores are told
// (RETRO_ENVIRONMENT_PSXR_GET_FOVEATION, notes/WAVE2-CONTRACT.md). The XR thread publishes one
// answer a frame (foveation_xr.cpp); the core's thread reads the latest (libretro_core.cpp). The
// gaze smoothing is Azahar VR's (src/video_core/vr_gaze.h Publish); the mapping into each eye's
// picture is PSXR's: the screen is a quad (or a curved screen taken as its flat chord), a tracked
// frame is each eye's own projection. No OpenXR or Vulkan here: pure, unit-tested.

#pragma once

#include <cstdint>

#include "vr/foveation/foveation_rings.h"

namespace PSXR::VR::Foveation {

/// The shared device has VK_KHR_fragment_shading_rate with attachmentFragmentShadingRate (set by
/// the libretro host when it makes the device; read by the menu's lock and the core's call).
void SetDeviceCanFoveate(bool can);
bool DeviceCanFoveate();

/// What the cores get: the rings and each eye's full rate centre in its own picture (0..1, v down,
/// the eye's part of the image the core hands over).
struct Answer {
    Params params;              ///< level 0: Off (the call still answers: it changes live)
    float u[2] = {0.5f, 0.5f};  ///< per eye (0 left, 1 right); a mono picture: both the same
    float v[2] = {0.5f, 0.5f};
    bool gaze = false;          ///< from the eyes (XR_EXT_eye_gaze_interaction), else fixed
    uint64_t serial = 0;        ///< new for each published frame
};

void Publish(const Answer& answer);
/// The latest answer (level 0 and the centre until anything was published).
Answer Latest();

// ---- Maths (the XR thread) ----

struct Vec3 {
    float x = 0, y = 0, z = 0;
};
struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};
Vec3 Rotate(const Quat& q, const Vec3& v);
Quat Conjugate(const Quat& q);

/// Where a ray from `origin` along `dir` meets a quad at `pose_pos`/`pose_rot` of `width` x
/// `height` metres (OpenXR's quad: x right, y up, seen from +Z), as the picture's (u, v), v down.
/// False when the ray runs along the quad or away from it.
bool QuadPoint(const Vec3& origin, const Vec3& dir, const Vec3& pose_pos, const Quat& pose_rot,
               float width, float height, float& u, float& v);

/// A direction in an eye's view space (-Z ahead) in that eye's picture drawn for `fov_tan`
/// (left, right, up, down; positive tangents), (u, v) with v down. False when it points behind.
bool ProjectionPoint(const Vec3& dir_in_eye, const float fov_tan[4], float& u, float& v);

/// Azahar's smoothing: half of the last centre kept, so a saccade doesn't show coarse pixels
/// where the eyes land. Held within -0.1..1.1 of the picture.
class Smoother {
public:
    void Reset() { valid[0] = valid[1] = false; }
    void Step(float& u, float& v, int eye);

private:
    bool valid[2] = {false, false};
    float last_u[2] = {0.5f, 0.5f}, last_v[2] = {0.5f, 0.5f};
};

} // namespace PSXR::VR::Foveation
