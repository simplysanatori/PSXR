// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR display: Azahar VR's toast (src/frame_xr/hud.cpp, release/v1.6.0-rc3 c00087c07): its
// drawing (a rounded box as wide as the text, toast_fit.h; one line in the large font, else two in
// the small one; "°" as a small ring) and its places. Azahar's own toasts ("Quick Saved", "Quick
// Loaded", "No Quick Save", "Fast Forward", "Normal Speed", "Left Stick: D-Pad", "Left Stick:
// Circle Pad") go in the game screen's top-right corner for 1.5 s when a screen with a picture is
// there and both eyes see that corner; every other message (ShowToastText) ahead of where you look,
// 0.9 m away and 0.25 m below eye level, level, for 2 s (Short) or 5 s (Long), and brought in front
// of the screen when it is nearer (toast_depth.h). A newer text replaces the one showing in its
// place. No shader badge or Autosaved label in PSXR, so the corner toast never goes lower.

#pragma once

#include "vr/frame_hooks.h"
#include "vr/menu/toast_fit.h"
#include "vr/ui/toast_depth.h"
#include "frame_xr/ui/ui_canvas.h"

#include <mutex>
#include <string>

namespace PSXR::VR::UI
{
class HudToast
{
public:
    /// Any thread. One of Azahar's own toasts by its text goes in the corner (ToastTimeOf: Brief);
    /// any other text ahead for `time`.
    void Show(const std::string& text, FrameXr::ToastTime time = FrameXr::ToastTime::Short);
    /// Any thread: takes `text` back before its time, if it is the one showing or waiting.
    void Hide(const std::string& text);
    /// Any thread: nothing shows (the session ends).
    void Clear();
    /// The XR thread, each frame: draws a new toast into `out`'s Toast picture and puts the quad
    /// in quads[kQuadToast] while one shows.
    void Frame(const FrameInput& in, FrameOverlay* out);

private:
    std::mutex mutex;
    std::string request;         ///< mutex
    FrameXr::ToastTime request_time = FrameXr::ToastTime::Short; ///< mutex
    bool requested = false;      ///< mutex
    std::string hide_request;    ///< mutex
    bool hide_requested = false; ///< mutex
    bool clear_requested = false; ///< mutex

    frame_xr::ui::Canvas canvas;
    FrameXr::ToastFit::Box box;
    bool showing = false;
    bool corner = false;   ///< Azahar's own toast in the screen's corner
    bool own_kind = false; ///< the one showing is one of Azahar's own
    std::string shown_text;
    int64_t since_ns = 0, length_ns = 0;
    XrPosef pose{{0, 0, 0, 1}, {0, 0, 0}};
    FrameXr::ToastDepth::Ease ease;
    bool nearer_logged = false;
};
}  // namespace PSXR::VR::UI
