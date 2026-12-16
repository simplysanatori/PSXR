// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-menu: Azahar VR's src/frame_xr/input/actions.{h,cpp} (5ad948b5c) without the PC
// profiles, the haptics and the Index trackpads. Fills the InputFrame copied into vr/pointer.

#pragma once

#include <array>
#include <string>

#include "frame_xr/input/input_frame.h"
#include "vr/xr_includes.h"

namespace PSXR::VR {

/// One action set with the Steam Frame's and Touch's bindings, read once per display frame. All
/// of it on the XR thread (the one that calls xrWaitFrame and xrSyncActions).
class XrActions {
public:
    /// Gives /interaction_profiles/valve/frame_controller. Without it SteamVR translates the
    /// Frame's controllers into another profile and the D-pad, View and the bumpers are missing.
    static constexpr const char* kFrameControllerExtension = "XR_VALVE_frame_controller_interaction";
    /// PSXR android: the VIVE XR Elite's controllers (asked for on Android only).
    static constexpr const char* kFocus3ControllerExtension = "XR_HTC_vive_focus3_controller_interaction";

    XrActions() = default;
    ~XrActions();
    XrActions(const XrActions&) = delete;
    XrActions& operator=(const XrActions&) = delete;

    /// After xrCreateInstance: the actions and the suggested bindings. `has_frame_controller`:
    /// kFrameControllerExtension was enabled; `has_focus3`: kFocus3ControllerExtension was.
    bool Create(XrInstance instance, bool has_frame_controller, bool has_focus3 = false);
    /// After xrCreateSession: attaches the set and makes the aim spaces.
    bool Attach(XrSession session);
    /// xrSyncActions, every action, the aim poses and the head (`view` in `base`) at `time`.
    /// False when the sync failed; `out` is then left as it was.
    bool Sync(XrSpace base, XrSpace view, XrTime time, FrameXr::Input::InputFrame& out);
    /// The right controller's interaction profile (else the left one's), empty for none.
    std::string CurrentProfile() const;
    /// The aim spaces (before xrDestroySession).
    void DetachSession();
    /// The actions and the set (before xrDestroyInstance).
    void Destroy();
    /// PSXR foveation: the set, for the gaze action (vr/foveation/foveation_xr.h).
    XrActionSet Set() const { return set; }

private:
    XrInstance instance = XR_NULL_HANDLE;
    XrSession session = XR_NULL_HANDLE;
    XrActionSet set = XR_NULL_HANDLE;
    std::array<XrPath, FrameXr::Input::kNumHands> hand_path{};
    // Per hand (/user/hand/left and /user/hand/right).
    XrAction trigger = XR_NULL_HANDLE, squeeze = XR_NULL_HANDLE, bumper = XR_NULL_HANDLE,
             stick = XR_NULL_HANDLE, stick_click = XR_NULL_HANDLE, aim_pose = XR_NULL_HANDLE;
    // One of each.
    XrAction a = XR_NULL_HANDLE, b = XR_NULL_HANDLE, x = XR_NULL_HANDLE, y = XR_NULL_HANDLE,
             menu = XR_NULL_HANDLE, view = XR_NULL_HANDLE, dpad_up = XR_NULL_HANDLE,
             dpad_down = XR_NULL_HANDLE, dpad_left = XR_NULL_HANDLE, dpad_right = XR_NULL_HANDLE;
    std::array<XrSpace, FrameXr::Input::kNumHands> aim_space{};
};

} // namespace PSXR::VR
