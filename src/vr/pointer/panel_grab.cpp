// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/pointer/panel_grab.h"

#include <algorithm>

namespace FrameXr::Input {

void PanelGrab::Reset() {
    hand = -1;
    was = {true, true};
}

std::optional<Posef> PanelGrab::Update(const InputFrame& in, const PanelQuad& panel) {
    std::array<bool, 2> down{};
    for (size_t h = 0; h < 2; h++) {
        const HandInput& hi = in.hand[h];
        down[h] = hi.active && hi.grip > (was[h] ? kGripRelease : kGripPress);
    }
    if (hand >= 0 && !down[static_cast<size_t>(hand)]) {
        hand = -1; // let go: the menu stays where it is
    }
    if (hand < 0) {
        for (size_t h = 0; h < 2; h++) {
            if (!down[h] || was[h]) {
                continue;
            }
            const Posef& aim = in.hand[h].aim;
            if (!IntersectQuad(RayFromPose(aim), panel).in_bounds) {
                continue;
            }
            hand = static_cast<int>(h);
            local = Transform(Inverse(aim), panel.pose.position);
            break;
        }
    }
    was = down;
    if (hand < 0 || !in.head_active) {
        return std::nullopt;
    }
    const Vec3f head = in.head.position;
    Vec3f at = Transform(in.hand[static_cast<size_t>(hand)].aim, local);
    // Not into the head, nor out of reach of the beams' clicks.
    const Vec3f from_head = at - head;
    const float d = Length(from_head);
    if (d > 1e-3f) {
        at = head + from_head * (std::clamp(d, kNearest, kFarthest) / d);
    }
    return Posef{FaceViewer(at, head, {0.0f, 1.0f, 0.0f}), at};
}

} // namespace FrameXr::Input
