// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR menu-perf: a grip moves the VR menu, as Azahar VR's in-game menu (controls.cpp
// MoveMenuByGrip, "AzaharVR menugrab", 640d4a51b): a grip pressed while its beam is on the menu
// holds it; the menu then keeps its place in that hand's space and turns to face the head, no
// nearer than 0.6 m and no farther than 3 m, until the grip is let go, and stays where it was let
// go. A grip already down when the menu opens grabs nothing until it is let go. Azahar does this
// with the Frame's controllers only (a PC scheme's grips are game buttons); PSXR's Quest layout
// changes tabs with the grips. No OpenXR here (unit tested).

#pragma once

#include <array>
#include <optional>

#include "frame_xr/input/geometry.h"
#include "frame_xr/input/input_frame.h"

namespace FrameXr::Input {

class PanelGrab {
public:
    /// Azahar's grip thresholds (immersive_layout.h kGripPress, kGripRelease).
    static constexpr float kGripPress = 0.60f;
    static constexpr float kGripRelease = 0.40f;
    /// Azahar's kMenuNearest and kMenuGrabFarthest (from the head).
    static constexpr float kNearest = 0.6f;
    static constexpr float kFarthest = 3.0f;

    /// The menu opened: nothing held; grips down now count only once let go.
    void Reset();
    /// Each frame the menu shows: the grips, and the panel where it is. A new pose while a hand
    /// holds it (and the head is known), else none.
    std::optional<Posef> Update(const InputFrame& in, const PanelQuad& panel);
    /// The hand holding the menu (0 left, 1 right), or -1.
    int Hand() const {
        return hand;
    }

private:
    int hand = -1;
    Vec3f local{}; ///< the menu's centre in the holding hand's aim space
    std::array<bool, 2> was{true, true};
};

} // namespace FrameXr::Input
