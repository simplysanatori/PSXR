// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR display: PSXR's Qt window in the headset, Azahar VR's way (release/v1.6.0-rc3
// frame_xr/controls.cpp VrUi::WindowFrame, SetHomePanel, EnterMenu's placement): the Qt side
// (pcsx2-qt/PSXR/frame_mirror.cpp, Azahar's FrameMirror) renders the main window with its menus
// and dialogs into an image, the window's panel (mirror_panel.h) shows it and sends the beams'
// clicks, the stick's scrolling and B back; the headset keyboard (keyboard/keyboard_panel.h)
// sits under it. Shown while no game runs, and over the paused game when the VR menu asks for
// PSXR's Window. The overlays go out through the shell's FrameOverlay (frame_hooks.h).
// Desktop and Frame only: Android has no Qt window (nothing calls SetHomePanel there).

#pragma once

#include <optional>

#include "vr/frame_hooks.h"
#include "frame_xr/input/input_frame.h"
#include "vr/qt_mirror/frame_xr_shim.h"

namespace PSXR::VR::WindowPanel {

/// A Qt side gave the panel its handler (FrameXr::SetHomePanel). Any thread.
bool Enabled();
/// Azahar's menu_window: the in-game menu shows PSXR's window, not the tab menu (the Qt side's
/// FrameXr::SetInGameMenuWindow: the menu's tile, or a dialog over the game). Any thread.
bool MenuWindow();
/// Azahar's SetInGameMenu(false): the next in-game menu opens on the tab menu. Any thread.
void ClearMenuWindow();

/// What the panel showed this frame, for the beams and the dots.
struct Shown {
    bool visible = false;
    XrPosef pose{{0, 0, 0, 1}, {0, 0, 0}};
    float width_m = 0.0f, height_m = 0.0f;
    std::optional<XrPosef> cursor;          ///< the window's dot
    std::optional<XrPosef> keyboard_cursor; ///< the keyboard's dot
    bool keyboard_visible = false;
    XrPosef keyboard_pose{{0, 0, 0, 1}, {0, 0, 0}};
    float keyboard_width_m = 0.0f, keyboard_height_m = 0.0f;
};

/// The XR thread, each frame the window shows: the keyboard first (it takes its hands from the
/// window), then the window; their quads into `out` (kQuadWindow, kQuadKb*, kQuadDot). The dot
/// is `dot_m` wide.
Shown Frame(const FrameInput& in, const FrameXr::Input::InputFrame& input, bool have_input,
            FrameOverlay* out, float dot_m);
/// The XR thread: not shown this frame (held buttons let go once).
void Hide();
/// The XR thread: in front of the head as the VR menu opens (Azahar's EnterMenu): `d` metres
/// ahead, level; Restore puts it back where it was at home.
void PlaceForMenu(const FrameXr::Input::InputFrame& input, float d);
void Restore();
/// The XR thread, before the session ends: the swapchains go with it.
void Destroy();

/// PSXR display: Azahar's Flat game list (controls.cpp FlatFrame, no game): the D-pad or the left
/// stick step the window's game list, A twice quickly starts the game (no beam: one A does
/// nothing). Any thread that reads the Flat pad, once a frame; false when the list does not take
/// the pad now (the window's other controls have it).
/// `allowed`: PSXR's own condition on top of Azahar's (the window's focus is on the list).
bool FlatListFrame(bool dpad_up, bool dpad_down, float stick_y, bool a, int64_t now_ns,
                   bool allowed = true);

/// PSXR display: Azahar VR's cursor dot (AddCursor, the mapper's Cursor) at `pose`, `size_m`
/// wide, in the right hand's dot slot (a grip holding the game's screen).
void CursorDot(const XrPosef& pose, float size_m, FrameOverlay* out);

} // namespace PSXR::VR::WindowPanel
