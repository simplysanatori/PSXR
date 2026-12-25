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
    /// The game has 3D: its core's <prefix>_has_3d read-back was true once (now or in an earlier
    /// run), hasn't said false, or has no layers for a Diorama. False: only Off is offered.
    bool has_3d = true;
    /// The core has an Immersive mode at all (psxr_ps1_immersive, psxr_psp_vr immersive).
    bool immersive = false;
    /// The core's <prefix>_immersive_ok read-back: Display's Immersive unlocks.
    bool immersive_ok = false;
    /// PSXR next-scale: World Scale changes this game's Immersive: the core lists
    /// <prefix>_world_scale and its <prefix>_immersive_3d read-back isn't "false" (a PS2 game
    /// whose camera profile has no units a metre).
    bool world_scale = true;
    /// PSXR n-immersive: the core lists <prefix>_camera_pullback, <prefix>_hud_spacing_x and _y; and each
    /// eye of Immersive has its own picture (<prefix>_immersive_3d isn't "false"): the PS2 tells the HUD
    /// from the world only then.
    bool camera_pullback = true;
    bool hud_spacing = true;
    bool immersive_eyes = true;
    /// The core draws Immersive in a window of its own (it answers <prefix>_immersive_window: the PS2), and
    /// this game's can be sized ("true"): Screen Size, Horizontal and Vertical Scale.
    bool immersive_window = true;
    bool immersive_window_sizes = true;
    /// In Geometry 3D the core draws the 3D, so a row works only where the core has its option:
    /// <prefix>_stereo_separation, _stereo_convergence, _hud_depth, _dominant_eye, _3d_fov,
    /// _window_parallax.
    bool geometry_depth = true;
    bool geometry_convergence = true;
    bool geometry_hud_depth = true;
    bool geometry_dominant_eye = true;
    bool geometry_fov = true;
    bool geometry_parallax = true;
    /// Eye-Tracked Convergence in Geometry 3D: the core takes a new convergence each frame.
    bool geometry_eyes = true;

    bool operator==(const ThreeDCaps&) const = default;
};

} // namespace PSXR::VR
