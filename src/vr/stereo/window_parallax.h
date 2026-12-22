// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Window Parallax in Geometry 3D: the head's sideways move for the cores that draw the eyes
// themselves (PSXR_GET_HEAD_OFFSET, pcsx2-qt/PSXR/PsxrVrHost.cpp). No dependencies.

#pragma once

#include <algorithm>
#include <atomic>

namespace PSXR::VR::WindowParallax {

/// Azahar VR's g_holo_x: the head's sideways move from in front of the screen, in half eye
/// distances, right positive (session.cpp UpdateWindowParallax, the XR thread). 0: no session, no
/// tracked head.
inline std::atomic<float> g_head{0.0f};

/// Any thread: at most one eye's shift either way (Azahar's clamp).
inline float Now() {
    return std::clamp(g_head.load(std::memory_order_relaxed), -1.0f, 1.0f);
}

} // namespace PSXR::VR::WindowParallax
