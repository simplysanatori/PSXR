// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR host3d: what the running game's core can do in 3D, for the menu's 3D rows
// (vr/menu/menu_settings_3d.cpp) and vr/stereo/stereo_screen.h. No dependencies.

#pragma once

namespace PSXR::VR {

struct ThreeDCaps {
    /// A core runs and was asked; false: every row is offered (no game, or the menu's dump).
    bool known = false;
    /// 3D Conversion's choices the core has (Geometry 3D: its stereo option; Z-Buffer 3D: psxr_depth).
    bool zbuffer = true;
    bool geometry = true;
    /// The core's <prefix>_has_3d read-back (true until it says otherwise). False: only Off is
    /// offered. Diorama for 2D games (psxr/diorama) is offered here when that lane lands.
    bool has_3d = true;
    /// The core has an Immersive mode at all (psxr_ps1_immersive, psxr_psp_vr immersive).
    bool immersive = false;
    /// The core's <prefix>_immersive_ok read-back: Display's Immersive unlocks.
    bool immersive_ok = false;
    /// In Geometry 3D the core draws the 3D, so a row works only where the core has its option:
    /// <prefix>_stereo_separation, _stereo_convergence, _hud_depth, _dominant_eye, _3d_fov.
    bool geometry_depth = true;
    bool geometry_convergence = true;
    bool geometry_hud_depth = true;
    bool geometry_dominant_eye = true;
    bool geometry_fov = true;

    bool operator==(const ThreeDCaps&) const = default;
};

} // namespace PSXR::VR
