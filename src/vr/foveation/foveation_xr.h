// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR foveation, the XR thread: the eye gaze (XR_EXT_eye_gaze_interaction's pose, as Azahar VR's
// input/actions.cpp: one pose action on the host's action set, bound to
// /user/eyes_ext/input/gaze_ext/pose) and each frame's answer for the cores (foveation_state.h).
// Only XR_EXT_eye_gaze_interaction is asked for: SteamVR on the Frame refused the instance with
// the META/FB foveation extensions (Azahar's lesson). Without a gaze the centre is where the head
// points (fixed foveation), as Azahar's Centre().

#pragma once

#include "vr/settings_store.h"
#include "vr/xr_includes.h"

namespace PSXR::VR::Foveation {

inline constexpr const char* kEyeGazeExtension = "XR_EXT_eye_gaze_interaction";

/// After xrCreateInstance, before the action sets are attached: the gaze action on `set` and its
/// binding, when the instance has kEyeGazeExtension.
void XrInstanceMade(XrInstance instance, XrActionSet set, bool has_eye_gaze);
/// After xrAttachSessionActionSets: the gaze's space.
void XrSessionMade(XrSession session);
/// Before xrDestroySession / xrDestroyInstance.
void XrSessionEnding();
void XrInstanceEnding();

/// One frame's picture as the headset shows it.
struct FramePicture {
    bool screen = false;   ///< a screen (quad or curve) at `pose`, `size`
    XrPosef pose{};
    XrExtent2Df size{};
    bool stereo = false;   ///< each eye has its own picture (else both see one)
    bool tracked = false;  ///< a projection layer drawn for `fov_tan` (each eye's)
    bool one_picture = false; ///< tracked, both eyes one picture (their mean field of view)
    float fov_tan[2][4] = {};
    XrQuaternionf turn{0, 0, 0, 1}; ///< tracked: the picture's turn from the head (immersive_window.h)
    bool menu_open = false; ///< the menu is up: Eye-Tracked Convergence rests
};

/// Each frame, after the controllers' sync: the gaze (when focused), each eye's centre in its
/// picture, the rings from the settings; published for GET_FOVEATION. Eye-Tracked Convergence's
/// point on the screen too (stereo/eye_convergence.h), while its row is on.
void XrFrame(XrSession session, XrSpace local_space, XrTime time, bool focused,
             const XrView located[2], bool located_ok, const FramePicture& picture,
             const SettingsStore* settings, const char* game);

} // namespace PSXR::VR::Foveation
