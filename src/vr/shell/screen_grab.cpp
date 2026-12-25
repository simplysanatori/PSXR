// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR display: see screen_grab.h.

#include "vr/shell/screen_grab.h"
#include "vr/log.h"

#include "frame_xr/input/geometry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

namespace PSXR::VR
{
namespace
{
namespace Fx = FrameXr::Input;
namespace Rig = FrameXr::Input::ScreenRig;

constexpr const char* kScreenPlacementFile = "screen-placement.txt"; // Azahar VR's controls.cpp
// mapper.h's Config: the grip's press and release, the stick's depth and size.
constexpr float kGripPress = 0.60f;
constexpr float kGripRelease = 0.40f;
constexpr float kDepthThreshold = 0.5f;
// Azahar's 3 m/s crossed from the nearest to twice the default distance in a second (the owner's Frame
// test, 2026-12-24): here a full stick doubles or halves the distance in about 0.7 s, near or far.
constexpr float kDepthRate = 1.0f; // of its distance, a second
// Azahar's nearest is 1 m, for its second screen below it. PSXR has one screen.
constexpr float kNearestZ = -0.6f;

Fx::Posef ToInput(const XrPosef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

XrPosef ToXr(const Fx::Posef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

// `b` in `a`'s frame, in the frame `a` is in.
Fx::Posef Compose(const Fx::Posef& a, const Fx::Posef& b) {
    return {Fx::Normalized(Fx::Multiply(a.orientation, b.orientation)), Fx::Transform(a, b.position)};
}
}  // namespace

void ScreenGrab::SetDirectory(const std::string& d) {
    dir = d;
}

void ScreenGrab::SetGame(const std::string& k) {
    if (k != key) {
        key = k;
        key_changed = true;
    }
}

uint64_t ScreenGrab::Title() const {
    if (key.empty()) {
        return 0;
    }
    uint64_t h = 1469598103934665603ull; // FNV-1a
    for (const unsigned char c : key) {
        h = (h ^ c) * 1099511628211ull;
    }
    return h == 0 ? 1 : h;
}

void ScreenGrab::WriteFile() {
    if (dir.empty()) {
        return;
    }
    const std::string path = dir + "/" + kScreenPlacementFile;
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << file.Format();
        if (!f.good()) {
            VR_LOG_WARNING("xr: could not save the screen placement");
            return;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) { // atomic, as Azahar's WriteFileAtomic
        VR_LOG_WARNING("xr: could not save the screen placement");
    }
}

void ScreenGrab::Save(const char* why) {
    const uint64_t title = Title();
    if (title == 0) {
        return;
    }
    Rig::Slots s;
    s.main = pose;
    s.main_scale = scale;
    file.Set(title, s);
    WriteFile();
    VR_LOG_INFO("xr: screen placement (%s): %.2f, %.2f, %.2f, size %.2f, for %s", why,
                pose.position.x, pose.position.y, pose.position.z, scale, key.c_str());
}

void ScreenGrab::Reset() {
    dragging = false;
    drag_hand = -1;
    moved = false;
    const uint64_t title = Title();
    if (title != 0 && file.Get(title)) {
        file.Erase(title);
        WriteFile();
        VR_LOG_INFO("xr: screen placement forgotten for %s (Reset Position)", key.c_str());
    }
}

void ScreenGrab::Update(const FrameInput& in, bool holding_allowed, const std::array<bool, 2>& busy,
                        FrameOverlay* out,
                        const std::function<void(const std::string&, FrameXr::ToastTime)>& toast,
                        const std::function<std::string(int)>& curve) {
    // WatchPlacement: a new game starts where it was left, else at the settings' place.
    if (key_changed) {
        key_changed = false;
        dragging = false;
        drag_hand = -1;
        if (!file_read && !dir.empty()) {
            file_read = true;
            std::ifstream f(dir + "/" + kScreenPlacementFile, std::ios::binary);
            if (f) {
                std::stringstream text;
                text << f.rdbuf();
                file.Parse(text.str());
            }
        }
        const auto saved = Title() != 0 ? file.Get(Title()) : std::nullopt;
        if (saved) {
            pose = saved->main; // in the frame Reset Position left (Azahar's recentred LOCAL)
            scale = Rig::ClampScale(saved->main_scale);
            moved = true;
            out->screen_move.active = true;
            out->screen_move.pose = ToXr(Compose(ToInput(in.anchor), pose));
            out->screen_move.height_m = scale;
            VR_LOG_INFO("xr: screen saved for this game: %.2f, %.2f, %.2f, size %.2f",
                        pose.position.x, pose.position.y, pose.position.z, scale);
        } else if (!key.empty()) {
            moved = false;
            out->screen_move.clear = true;
            VR_LOG_INFO("xr: screen at the defaults (none saved for this game)");
        }
    }
    const Fx::InputFrame* input = in.input;
    if (!in.have_input || !input) {
        if (dragging) {
            dragging = false;
            Save("moved");
        }
        grip_down = {};
        grip_was_down = {};
        return;
    }
    const float dt = last_ns != 0 ? std::clamp((input->time_ns - last_ns) * 1e-9f, 0.0f, 0.1f) : 0.0f;
    last_ns = input->time_ns;
    for (int h = 0; h < 2; h++) {
        const float g = input->hand[h].grip;
        grip_down[h] = g > (grip_down[h] ? kGripRelease : kGripPress);
    }
    // Azahar's maths run in its recentred LOCAL: here the frame Reset Position left (the anchor),
    // the viewer at its origin.
    const Fx::Posef anchor = ToInput(in.anchor);
    const Fx::Posef to_anchor = Fx::Inverse(anchor);
    const auto ray_of = [&](int h) {
        const Fx::Ray r = Fx::RayFromPose(input->hand[h].aim);
        return Fx::Ray{Fx::Transform(to_anchor, r.origin), Fx::Rotate(to_anchor.orientation, r.direction)};
    };
    Fx::PanelQuad screen;
    screen.pose = Compose(to_anchor, ToInput(in.screen.pose));
    screen.width_m = in.screen.width_m;
    screen.height_m = in.screen.height_m;
    screen.curve_radius = in.screen.curve_radius_m;
    screen.visible = in.screen.visible;

    if (dragging && (!grip_down[drag_hand] || !input->hand[drag_hand].active || !holding_allowed ||
                     !screen.visible)) {
        dragging = false;
        VR_LOG_INFO("xr: screens moved: top at %.2f, %.2f, %.2f, size %.2f (%.2f x %.2f m)",
                    pose.position.x, pose.position.y, pose.position.z, scale, in.screen.width_m,
                    in.screen.height_m);
        Save("moved"); // per game
        drag_hand = -1;
        // Azahar's: the final size, when the grip changed it.
        if (grab_scale > 0.0f && std::abs(scale / grab_scale - 1.0f) > 0.02f) {
            toast(FrameXr::Immersive::Names::ScreenSizeToast(scale, false, false),
                  FrameXr::ToastTime::Short);
        }
        grab_scale = 0.0f;
    }
    // A grip pressed that took nothing says why (the Frame's log, 2026-12-17: no way to tell a
    // refused grab from one never tried).
    if (!dragging && !(holding_allowed && screen.visible)) {
        for (int h = 0; h < 2; h++) {
            if (grip_down[h] && !grip_was_down[h]) {
                VR_LOG_INFO("xr: the %s grip took nothing: %s", h == 0 ? "left" : "right",
                            !holding_allowed ? "not the screen's now (Immersive, the window or no game)"
                                             : "no screen on view");
            }
        }
    }
    if (!dragging && holding_allowed && screen.visible) {
        for (int h = 0; h < 2 && !dragging; h++) {
            if (!grip_down[h] || grip_was_down[h] || !input->hand[h].active) {
                if (grip_down[h] && !grip_was_down[h]) {
                    VR_LOG_INFO("xr: the %s grip took nothing: its aim isn't tracked",
                                h == 0 ? "left" : "right");
                }
                continue;
            }
            if (busy[static_cast<size_t>(h)]) {
                continue; // the menu's
            }
            const Fx::QuadHit hit = Fx::IntersectQuad(ray_of(h), screen);
            if (!(hit.on_plane && hit.in_bounds)) {
                VR_LOG_INFO("xr: the %s grip took nothing: its beam misses the screen (%s, at %.2f, "
                            "%.2f, %.2f; screen %.2f x %.2f m at %.2f, %.2f, %.2f)",
                            h == 0 ? "left" : "right", hit.on_plane ? "outside it" : "not toward it",
                            hit.point_world.x, hit.point_world.y, hit.point_world.z, screen.width_m,
                            screen.height_m, screen.pose.position.x, screen.pose.position.y,
                            screen.pose.position.z);
            }
            if (hit.on_plane && hit.in_bounds) {
                dragging = true;
                drag_hand = h;
                pose = screen.pose;
                scale = Rig::ClampScale(in.screen.height_m);
                grab_offset = hit.point_world - pose.position;
                reanchor = false;
                grab_scale = scale;
                size_toast.Reset();
                VR_LOG_INFO("xr: the %s grip holds the screen", h == 0 ? "left" : "right");
            }
        }
    }
    grip_was_down = grip_down;

    // The D-pad while a grip holds the screen: a step about you, Screen Curve.
    Fx::InputFrame pad = *input;
    const Rig::DpadNudger::Steps nudge = nudger.Filter(pad, dragging);
    if (!dragging) {
        return;
    }
    const Fx::HandInput& hand = input->hand[drag_hand];
    const Fx::QuadHit hit = Fx::IntersectQuad(ray_of(drag_hand), screen);
    Fx::Posef rel = pose;
    if (hit.on_plane && reanchor) {
        reanchor = false; // nudged under the hand: carry on from where it is now
        grab_offset = hit.point_world - screen.pose.position;
    }
    if (hit.on_plane) {
        Fx::Vec3f target = hit.point_world - grab_offset;
        target.x = rel.position.x; // horizontal_lock: not sideways (the D-pad turns it)
        Fx::DragLimits limits;
        limits.max_z = kNearestZ;
        if (auto m = Fx::SolveSphereDrag(rel, target, {0, 0, 0}, nullptr, limits)) {
            rel = *m;
        }
        // The mapper's cursor: the dot where the beam meets the held screen.
        Fx::Posef dot{screen.pose.orientation, hit.point_world};
        cursor = ToXr(Compose(anchor, dot));
        cursor_m = 0.01f + 0.003f * hit.t;
        cursor_shown = true;
    } else {
        cursor_shown = false;
    }
    if (std::abs(hand.stick.y) > kDepthThreshold) {
        rel.position.z = Fx::ApplyDepth(rel.position.z, -hand.stick.y * kDepthRate * std::abs(rel.position.z) * dt,
                                        kNearestZ, -30.0f);
    }
    if (std::abs(hand.stick.x) > kDepthThreshold) {
        scale = Rig::ScaleWithStick(scale, hand.stick.x, dt, 0.0f);
    }
    // Azahar's: the size while the stick changes it ("Screen Size: 137%").
    if (grab_scale > 0.0f && std::abs(scale / grab_scale - 1.0f) > 0.005f &&
        size_toast.Due(FrameXr::Immersive::Names::ScreenSizeWhole(scale), input->time_ns)) {
        toast(FrameXr::Immersive::Names::ScreenSizeToast(scale, false, false),
              FrameXr::ToastTime::Short);
    }
    if (nudge.right != 0) {
        if (const auto n = Rig::NudgeTop(rel, nudge.right, 0)) {
            rel = *n;
            reanchor = true;
            toast(Rig::MovedToast(nudge.right, 0), FrameXr::ToastTime::Short);
            VR_LOG_INFO("xr: screens nudged %d: top at %.2f, %.2f, %.2f", nudge.right,
                        rel.position.x, rel.position.y, rel.position.z);
        }
    }
    if (nudge.up_presses != 0) {
        const std::string t = curve(nudge.up_presses > 0 ? 1 : -1);
        if (!t.empty()) {
            toast(t, FrameXr::ToastTime::Short);
            reanchor = true; // the surface under the hand moved
        }
    }
    pose = rel;
    moved = true;
    out->screen_move.active = true;
    out->screen_move.pose = ToXr(Compose(anchor, pose));
    out->screen_move.height_m = scale;
}
}  // namespace PSXR::VR
