// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR foveation, the XR thread (foveation_xr.h). The gaze action and its space follow Azahar
// VR's input/actions.cpp (AzaharVR foveation) and controls.cpp SampleFoveationGaze.

#include "vr/foveation/foveation_xr.h"

#include <chrono>
#include <cstdio>
#include <cmath>
#include <string>

#include "vr/foveation/foveation_settings.h"
#include "vr/foveation/foveation_state.h"
#include "vr/log.h"
#include "vr/settings_store.h"
#include "vr/stereo/eye_convergence.h"
#include "vr/xr_loader.h"

namespace PSXR::VR::Foveation {
namespace {

struct Gaze {
    XrInstance instance = XR_NULL_HANDLE;
    XrAction action = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE;
    Smoother smoother;
    bool logged_source = false;
    uint32_t samples = 0, valid = 0;
    std::chrono::steady_clock::time_point last_log{};
    int last_level = -1;
    unsigned last_rings = 0; ///< PSXR next-rows: rings and rates as logged last
    Smoother screen_smoother; ///< Eye-Tracked Convergence's point
    bool screen_published = false;
};
Gaze s_gaze;

Vec3 ToVec(const XrVector3f& v) {
    return {v.x, v.y, v.z};
}
Quat ToQuat(const XrQuaternionf& q) {
    return {q.x, q.y, q.z, q.w};
}

/// The gaze in `base`: where the eyes are and the direction they look (-Z of the gaze pose).
bool LocateGaze(XrSession session, XrSpace base, XrTime time, Vec3& origin, Vec3& dir) {
    if (s_gaze.space == XR_NULL_HANDLE) {
        return false;
    }
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = s_gaze.action;
    XrActionStatePose state{XR_TYPE_ACTION_STATE_POSE};
    if (XR_FAILED(Xr().xrGetActionStatePose(session, &info, &state)) || !state.isActive) {
        return false;
    }
    XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(Xr().xrLocateSpace(s_gaze.space, base, time, &loc)) ||
        !(loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) ||
        !(loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT)) { // Azahar: a real gaze
        return false;
    }
    origin = ToVec(loc.pose.position);
    dir = Rotate(ToQuat(loc.pose.orientation), {0.0f, 0.0f, -1.0f});
    return true;
}

/// The share of the frames with a gaze, every 10 seconds. Where it is stays out of the log.
void CountGaze(bool gaze) {
    s_gaze.samples++;
    if (gaze) {
        s_gaze.valid++;
        if (!s_gaze.logged_source) {
            s_gaze.logged_source = true;
            VR_LOG_INFO("xr: foveation gaze source: %s", kEyeGazeExtension);
        }
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - s_gaze.last_log > std::chrono::seconds(10)) {
        if (s_gaze.last_log.time_since_epoch().count() != 0) {
            VR_LOG_INFO("xr: foveation gaze valid %u%% of %u frames",
                        100 * s_gaze.valid / s_gaze.samples, s_gaze.samples);
        }
        s_gaze.last_log = now;
        s_gaze.samples = s_gaze.valid = 0;
    }
}

/// Eye-Tracked Convergence: where the gaze itself (not each eye) meets the screen, smoothed as the
/// foveation's centre (Azahar's Gaze::Publish and PublishTopUv). Beside the screen: no gaze.
void PublishScreenPoint(bool gaze, const Vec3& origin, const Vec3& dir, const FramePicture& picture) {
    EyeConvergence::GazePoint p;
    if (gaze) {
        p.valid = QuadPoint(origin, dir, ToVec(picture.pose.position),
                            ToQuat(picture.pose.orientation), picture.size.width,
                            picture.size.height, p.u, p.v) &&
                  p.u >= 0.0f && p.u <= 1.0f && p.v >= 0.0f && p.v <= 1.0f;
    }
    if (p.valid) {
        s_gaze.screen_smoother.Step(p.u, p.v, 0);
    } else {
        s_gaze.screen_smoother.Reset();
    }
    s_gaze.screen_published = p.valid;
    EyeConvergence::PublishGaze(p);
}

} // namespace

void XrInstanceMade(XrInstance instance, XrActionSet set, bool has_eye_gaze) {
    s_gaze = {};
    s_gaze.instance = instance;
    if (!has_eye_gaze || set == XR_NULL_HANDLE) {
        VR_LOG_INFO("xr: foveation: no eye gaze (%s not enabled): fixed, sharp where the head "
                    "points",
                    kEyeGazeExtension);
        return;
    }
    XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
    ci.actionType = XR_ACTION_TYPE_POSE_INPUT;
    std::snprintf(ci.actionName, sizeof(ci.actionName), "gaze");
    std::snprintf(ci.localizedActionName, sizeof(ci.localizedActionName), "Gaze");
    if (XR_FAILED(Xr().xrCreateAction(set, &ci, &s_gaze.action))) {
        s_gaze.action = XR_NULL_HANDLE;
        VR_LOG_ERROR("xr: foveation: the gaze action could not be made");
        return;
    }
    XrPath profile = XR_NULL_PATH, pose = XR_NULL_PATH;
    Xr().xrStringToPath(instance, "/interaction_profiles/ext/eye_gaze_interaction", &profile);
    Xr().xrStringToPath(instance, "/user/eyes_ext/input/gaze_ext/pose", &pose);
    XrActionSuggestedBinding binding{s_gaze.action, pose};
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = profile;
    suggested.suggestedBindings = &binding;
    suggested.countSuggestedBindings = 1;
    const XrResult r = Xr().xrSuggestInteractionProfileBindings(instance, &suggested);
    VR_LOG_INFO("xr: foveation: suggested the eye gaze binding: %s", ResultName(r));
}

void XrSessionMade(XrSession session) {
    if (s_gaze.action == XR_NULL_HANDLE) {
        return;
    }
    XrActionSpaceCreateInfo ci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    ci.action = s_gaze.action;
    ci.poseInActionSpace.orientation.w = 1.0f;
    if (XR_FAILED(Xr().xrCreateActionSpace(session, &ci, &s_gaze.space))) {
        s_gaze.space = XR_NULL_HANDLE;
        VR_LOG_ERROR("xr: foveation: the gaze space could not be made");
    }
    s_gaze.smoother.Reset();
    s_gaze.screen_smoother.Reset();
}

void XrSessionEnding() {
    EyeConvergence::PublishGaze({});
    s_gaze.screen_published = false;
    if (s_gaze.space != XR_NULL_HANDLE) {
        Xr().xrDestroySpace(s_gaze.space);
        s_gaze.space = XR_NULL_HANDLE;
    }
}

void XrInstanceEnding() {
    XrSessionEnding();
    s_gaze.action = XR_NULL_HANDLE; // destroyed with its set
    s_gaze.instance = XR_NULL_HANDLE;
}

void XrFrame(XrSession session, XrSpace local_space, XrTime time, bool focused,
             const XrView located[2], bool located_ok, const FramePicture& picture,
             const SettingsStore* settings, const char* game) {
    Answer a;
    const bool can = DeviceCanFoveate();
    a.params = settings ? ReadParams(*settings, game ? game : "", can)
                        : (can ? EffectiveParams(0, true, 40, 70, 2, 4) : Params{});
    // PSXR next-rows: each change of level, ring or rate (the four ring rows' effect too).
    const unsigned rings = (a.params.inner_pct << 24) | (a.params.middle_pct << 16) |
                           (a.params.middle_rate << 8) | a.params.outer_rate;
    if (a.params.level != s_gaze.last_level || rings != s_gaze.last_rings) {
        s_gaze.last_level = a.params.level;
        s_gaze.last_rings = rings;
        VR_LOG_INFO("xr: foveation level %d (rings %u%%/%u%%, rates %u/%u), the device %s, eye "
                    "gaze %s",
                    a.params.level, a.params.inner_pct, a.params.middle_pct, a.params.middle_rate,
                    a.params.outer_rate, can ? "can foveate" : "can't foveate",
                    s_gaze.action ? "bound" : "none");
    }
    const bool converge = EyeConvergence::On();
    Vec3 origin, dir;
    const bool gaze = (converge || (a.params.level > 0 && located_ok)) && focused &&
                      LocateGaze(session, local_space, time, origin, dir);
    if (converge || s_gaze.screen_published) {
        PublishScreenPoint(converge && gaze && picture.screen && !picture.menu_open, origin, dir,
                           picture);
    }
    if (converge && (a.params.level <= 0 || !located_ok)) {
        CountGaze(gaze);
    }
    if (a.params.level <= 0 || !located_ok) {
        Publish(a);
        return;
    }
    CountGaze(gaze);
    if (!gaze) {
        s_gaze.smoother.Reset();
    }
    bool ok[2] = {false, false};
    for (int e = 0; e < 2; e++) {
        const Vec3 eye_pos = ToVec(located[e].pose.position);
        const Quat eye_rot = ToQuat(located[e].pose.orientation);
        // Without a gaze, each eye looks where the head points.
        const Vec3 look = gaze ? dir : Rotate(eye_rot, {0.0f, 0.0f, -1.0f});
        if (picture.tracked) {
            const float* fov = picture.fov_tan[e];
            float mean[4];
            if (picture.one_picture) {
                for (int i = 0; i < 4; i++) {
                    mean[i] = 0.5f * (picture.fov_tan[0][i] + picture.fov_tan[1][i]);
                }
                fov = mean;
            }
            ok[e] = ProjectionPoint(Rotate(Conjugate(ToQuat(picture.turn)), Rotate(Conjugate(eye_rot), look)),
                                    fov, a.u[e], a.v[e]);
        } else if (picture.screen) {
            // A curved screen is taken as its flat chord (the quad of the same pose and size).
            ok[e] = QuadPoint(eye_pos, look, ToVec(picture.pose.position),
                              ToQuat(picture.pose.orientation), picture.size.width,
                              picture.size.height, a.u[e], a.v[e]);
        }
        if (!ok[e]) {
            a.u[e] = a.v[e] = 0.5f;
        }
    }
    // One picture for both eyes: one centre, between the two.
    if (!picture.stereo && !picture.tracked) {
        a.u[0] = a.u[1] = 0.5f * (a.u[0] + a.u[1]);
        a.v[0] = a.v[1] = 0.5f * (a.v[0] + a.v[1]);
    } else if (picture.tracked && picture.one_picture) {
        a.u[0] = a.u[1] = 0.5f * (a.u[0] + a.u[1]);
        a.v[0] = a.v[1] = 0.5f * (a.v[0] + a.v[1]);
    }
    for (int e = 0; e < 2; e++) {
        if (gaze) {
            s_gaze.smoother.Step(a.u[e], a.v[e], e);
        } else {
            a.u[e] = std::fmin(std::fmax(a.u[e], -0.1f), 1.1f);
            a.v[e] = std::fmin(std::fmax(a.v[e], -0.1f), 1.1f);
        }
    }
    a.gaze = gaze;
    Publish(a);
}

} // namespace PSXR::VR::Foveation
