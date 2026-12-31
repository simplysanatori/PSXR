// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-menu: see xr_actions.h.

#include "vr/xr_actions.h"

#include <cstdio>
#include <cstring>
#include <vector>

#include "vr/log.h"
#include "vr/xr_loader.h"

namespace PSXR::VR {

namespace {

using FrameXr::Input::HandInput;
using FrameXr::Input::InputFrame;
using FrameXr::Input::kNumHands;
using FrameXr::Input::Posef;
using FrameXr::Input::Vec2f;
using Bindings = std::vector<XrActionSuggestedBinding>;

constexpr XrSpaceLocationFlags kValid =
    XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;

XrPath ToPath(XrInstance instance, const char* text) {
    XrPath path = XR_NULL_PATH;
    Xr().xrStringToPath(instance, text, &path);
    return path;
}

XrAction MakeAction(XrActionSet set, const char* name, const char* localized, XrActionType type,
                    const XrPath* subaction_paths, uint32_t subaction_count) {
    XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
    info.actionType = type;
    std::snprintf(info.actionName, sizeof(info.actionName), "%s", name);
    std::snprintf(info.localizedActionName, sizeof(info.localizedActionName), "%s", localized);
    info.countSubactionPaths = subaction_count;
    info.subactionPaths = subaction_paths;
    XrAction action = XR_NULL_HANDLE;
    const XrResult r = Xr().xrCreateAction(set, &info, &action);
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: xrCreateAction(%s): %s", name, ResultName(r));
        return XR_NULL_HANDLE;
    }
    return action;
}

XrActionStateGetInfo GetInfo(XrAction action, XrPath sub) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = action;
    info.subactionPath = sub;
    return info;
}

bool GetBool(XrSession session, XrAction action, XrPath sub) {
    const XrActionStateGetInfo info = GetInfo(action, sub);
    XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
    if (XR_FAILED(Xr().xrGetActionStateBoolean(session, &info, &state))) {
        return false;
    }
    return state.isActive && state.currentState;
}

float GetFloat(XrSession session, XrAction action, XrPath sub) {
    const XrActionStateGetInfo info = GetInfo(action, sub);
    XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
    if (XR_FAILED(Xr().xrGetActionStateFloat(session, &info, &state))) {
        return 0.0f;
    }
    return state.isActive ? state.currentState : 0.0f;
}

Vec2f GetVec2(XrSession session, XrAction action, XrPath sub) {
    const XrActionStateGetInfo info = GetInfo(action, sub);
    XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_FAILED(Xr().xrGetActionStateVector2f(session, &info, &state)) || !state.isActive) {
        return {};
    }
    return {state.currentState.x, state.currentState.y};
}

bool PoseActive(XrSession session, XrAction action, XrPath sub) {
    const XrActionStateGetInfo info = GetInfo(action, sub);
    XrActionStatePose state{XR_TYPE_ACTION_STATE_POSE};
    if (XR_FAILED(Xr().xrGetActionStatePose(session, &info, &state))) {
        return false;
    }
    return state.isActive == XR_TRUE;
}

Posef ToPose(const XrPosef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

bool Suggest(XrInstance instance, const char* profile, const Bindings& bindings) {
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = ToPath(instance, profile);
    suggested.suggestedBindings = bindings.data();
    suggested.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
    const XrResult r = Xr().xrSuggestInteractionProfileBindings(instance, &suggested);
    VR_LOG_INFO("xr: suggested bindings for %s: %s", profile, ResultName(r));
    return XR_SUCCEEDED(r);
}

} // namespace

XrActions::~XrActions() {
    Destroy();
}

bool XrActions::Create(XrInstance instance_, bool has_frame_controller, bool has_focus3) {
    Destroy();
    instance = instance_;
    hand_path[0] = ToPath(instance, "/user/hand/left");
    hand_path[1] = ToPath(instance, "/user/hand/right");

    XrActionSetCreateInfo set_info{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::snprintf(set_info.actionSetName, sizeof(set_info.actionSetName), "psxr_input");
    std::snprintf(set_info.localizedActionSetName, sizeof(set_info.localizedActionSetName), "PSXR");
    const XrResult r = Xr().xrCreateActionSet(instance, &set_info, &set);
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: xrCreateActionSet: %s", ResultName(r));
        set = XR_NULL_HANDLE;
        return false;
    }

    const XrPath* hands = hand_path.data();
    const auto per_hand = [&](const char* name, const char* shown, XrActionType type) {
        return MakeAction(set, name, shown, type, hands, 2);
    };
    const auto one = [&](const char* name, const char* shown) {
        return MakeAction(set, name, shown, XR_ACTION_TYPE_BOOLEAN_INPUT, nullptr, 0);
    };
    trigger = per_hand("trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT);
    squeeze = per_hand("squeeze", "Grip", XR_ACTION_TYPE_FLOAT_INPUT);
    bumper = per_hand("bumper", "Bumper", XR_ACTION_TYPE_BOOLEAN_INPUT);
    stick = per_hand("stick", "Stick", XR_ACTION_TYPE_VECTOR2F_INPUT);
    stick_click = per_hand("stick_click", "Stick Click", XR_ACTION_TYPE_BOOLEAN_INPUT);
    aim_pose = per_hand("aim_pose", "Aim", XR_ACTION_TYPE_POSE_INPUT);
    a = one("button_a", "A");
    b = one("button_b", "B");
    x = one("button_x", "X");
    y = one("button_y", "Y");
    menu = one("menu", "Menu");
    view = one("view", "View");
    dpad_up = one("dpad_up", "D-Pad Up");
    dpad_down = one("dpad_down", "D-Pad Down");
    dpad_left = one("dpad_left", "D-Pad Left");
    dpad_right = one("dpad_right", "D-Pad Right");
    for (const XrAction action : {trigger, squeeze, bumper, stick, stick_click, aim_pose, a, b, x, y,
                                  menu, view, dpad_up, dpad_down, dpad_left, dpad_right}) {
        if (action == XR_NULL_HANDLE) {
            return false;
        }
    }

    const auto path = [&](const std::string& text) { return ToPath(instance, text.c_str()); };
    const auto both = [&](Bindings& out, XrAction action, const std::string& input) {
        out.push_back({action, path("/user/hand/left/input/" + input)});
        out.push_back({action, path("/user/hand/right/input/" + input)});
    };
    if (has_frame_controller) {
        // A, B, X, Y and Menu on the right controller; View and the D-pad on the left one.
        const auto frame = [&](const std::string& squeeze_input) {
            Bindings out;
            both(out, stick, "thumbstick");
            both(out, stick_click, "thumbstick/click");
            both(out, trigger, "trigger/value");
            both(out, squeeze, squeeze_input);
            both(out, bumper, "bumper/click");
            both(out, aim_pose, "aim/pose");
            out.push_back({a, path("/user/hand/right/input/a/click")});
            out.push_back({b, path("/user/hand/right/input/b/click")});
            out.push_back({x, path("/user/hand/right/input/x/click")});
            out.push_back({y, path("/user/hand/right/input/y/click")});
            out.push_back({menu, path("/user/hand/right/input/menu/click")});
            out.push_back({view, path("/user/hand/left/input/view/click")});
            out.push_back({dpad_up, path("/user/hand/left/input/dpad_up/click")});
            out.push_back({dpad_down, path("/user/hand/left/input/dpad_down/click")});
            out.push_back({dpad_left, path("/user/hand/left/input/dpad_left/click")});
            out.push_back({dpad_right, path("/user/hand/left/input/dpad_right/click")});
            return out;
        };
        // Azahar's order: squeeze/value, else grip/value.
        constexpr const char* kFrame = "/interaction_profiles/valve/frame_controller";
        if (!Suggest(instance, kFrame, frame("squeeze/value"))) {
            Suggest(instance, kFrame, frame("grip/value"));
        }
    }
    // Quest and XR Elite: X, Y and Menu on the left controller.
    const auto touch = [&](const std::string& squeeze_input) {
        Bindings out;
        both(out, stick, "thumbstick");
        both(out, stick_click, "thumbstick/click");
        both(out, trigger, "trigger/value");
        both(out, squeeze, squeeze_input);
        both(out, aim_pose, "aim/pose");
        out.push_back({a, path("/user/hand/right/input/a/click")});
        out.push_back({b, path("/user/hand/right/input/b/click")});
        out.push_back({x, path("/user/hand/left/input/x/click")});
        out.push_back({y, path("/user/hand/left/input/y/click")});
        out.push_back({menu, path("/user/hand/left/input/menu/click")});
        return out;
    };
    Suggest(instance, "/interaction_profiles/oculus/touch_controller", touch("squeeze/value"));
    // PSXR android: the XR Elite's Focus 3 controllers (squeeze/value and the same buttons as
    // Touch). Quest 3/3S's Touch Plus takes the Touch bindings above.
    if (has_focus3) {
        // Azahar's order: squeeze/value, else squeeze/click.
        constexpr const char* kFocus3 = "/interaction_profiles/htc/vive_focus3_controller";
        if (!Suggest(instance, kFocus3, touch("squeeze/value"))) {
            Suggest(instance, kFocus3, touch("squeeze/click"));
        }
    }
    return true;
}

bool XrActions::Attach(XrSession session_) {
    if (set == XR_NULL_HANDLE) {
        return false;
    }
    XrSessionActionSetsAttachInfo info{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    info.countActionSets = 1;
    info.actionSets = &set;
    XrResult r = Xr().xrAttachSessionActionSets(session_, &info);
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: xrAttachSessionActionSets: %s", ResultName(r));
        return false;
    }
    session = session_;
    for (int h = 0; h < kNumHands; ++h) {
        XrActionSpaceCreateInfo ci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        ci.action = aim_pose;
        ci.subactionPath = hand_path[h];
        ci.poseInActionSpace.orientation.w = 1.0f;
        r = Xr().xrCreateActionSpace(session, &ci, &aim_space[h]);
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("xr: xrCreateActionSpace (hand %d): %s", h, ResultName(r));
            aim_space[h] = XR_NULL_HANDLE;
            return false;
        }
    }
    return true;
}

bool XrActions::Sync(XrSpace base, XrSpace view_space, XrTime time, InputFrame& out) {
    if (set == XR_NULL_HANDLE || session == XR_NULL_HANDLE) {
        return false;
    }
    auto& xr = Xr();
    XrActiveActionSet active{set, XR_NULL_PATH};
    XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    if (XR_FAILED(xr.xrSyncActions(session, &sync))) {
        return false;
    }
    InputFrame frame;
    frame.time_ns = static_cast<int64_t>(time);
    for (int h = 0; h < kNumHands; ++h) {
        const XrPath sub = hand_path[h];
        HandInput& hand = frame.hand[h];
        hand.trigger = GetFloat(session, trigger, sub);
        hand.grip = GetFloat(session, squeeze, sub);
        hand.bumper = GetBool(session, bumper, sub);
        hand.stick = GetVec2(session, stick, sub);
        hand.stick_click = GetBool(session, stick_click, sub);
        if (aim_space[h] != XR_NULL_HANDLE && PoseActive(session, aim_pose, sub)) {
            XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
            if (XR_SUCCEEDED(xr.xrLocateSpace(aim_space[h], base, time, &location)) &&
                (location.locationFlags & kValid) == kValid) {
                hand.active = true;
                hand.aim = ToPose(location.pose);
            }
        }
    }
    if (view_space != XR_NULL_HANDLE) {
        XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(xr.xrLocateSpace(view_space, base, time, &location)) &&
            (location.locationFlags & kValid) == kValid) {
            frame.head_active = true;
            frame.head = ToPose(location.pose);
        }
    }
    frame.a = GetBool(session, a, XR_NULL_PATH);
    frame.b = GetBool(session, b, XR_NULL_PATH);
    frame.x = GetBool(session, x, XR_NULL_PATH);
    frame.y = GetBool(session, y, XR_NULL_PATH);
    frame.menu = GetBool(session, menu, XR_NULL_PATH);
    frame.view = GetBool(session, view, XR_NULL_PATH);
    frame.dpad_up = GetBool(session, dpad_up, XR_NULL_PATH);
    frame.dpad_down = GetBool(session, dpad_down, XR_NULL_PATH);
    frame.dpad_left = GetBool(session, dpad_left, XR_NULL_PATH);
    frame.dpad_right = GetBool(session, dpad_right, XR_NULL_PATH);
    out = frame;
    return true;
}

std::string XrActions::CurrentProfile() const {
    if (session == XR_NULL_HANDLE || instance == XR_NULL_HANDLE) {
        return {};
    }
    for (const int h : {1, 0}) {
        XrInteractionProfileState state{XR_TYPE_INTERACTION_PROFILE_STATE};
        if (XR_FAILED(Xr().xrGetCurrentInteractionProfile(session, hand_path[h], &state)) ||
            state.interactionProfile == XR_NULL_PATH) {
            continue;
        }
        char text[XR_MAX_PATH_LENGTH] = {};
        uint32_t length = 0;
        if (XR_SUCCEEDED(Xr().xrPathToString(instance, state.interactionProfile, sizeof(text),
                                             &length, text))) {
            return text;
        }
    }
    return {};
}

void XrActions::DetachSession() {
    for (XrSpace& space : aim_space) {
        if (space != XR_NULL_HANDLE) {
            Xr().xrDestroySpace(space);
            space = XR_NULL_HANDLE;
        }
    }
    session = XR_NULL_HANDLE;
}

void XrActions::Destroy() {
    DetachSession();
    if (set != XR_NULL_HANDLE) {
        Xr().xrDestroyActionSet(set); // and its actions
        set = XR_NULL_HANDLE;
    }
    instance = XR_NULL_HANDLE;
}

} // namespace PSXR::VR
