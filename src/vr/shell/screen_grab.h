// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR display: Azahar VR's grip on the game's screen (release/v1.6.0-rc3 c00087c07: input/
// mapper.cpp's drag, controls.cpp GameFrame's move of the normal screen with Detach Screens Off,
// its D-pad nudge and Screen Curve steps, WatchPlacement and SavePlacement), for PSXR's one screen:
//  - a grip closed while its beam is on the screen holds it; the screen follows the beam up and
//    down (on the sphere round you, not sideways: horizontal_lock), that hand's stick up and down
//    moves it nearer and farther (3 m/s, no nearer than 1 m), left and right makes it smaller and
//    bigger (scale 0.5 to 10);
//  - while it holds the screen, the D-pad turns it about you a 0.5 degree step (left, right, held
//    to repeat, "Moved Left"/"Moved Right") and up and down step Screen Curve;
//  - let go, the place is saved for the game in screen-placement.txt (Azahar's file and lines;
//    the title id is the 64-bit FNV-1a of PSXR's per-game key, which is a serial or a file name);
//    a game starts where it was left, else at the settings' place; Reset Position puts it back
//    there and forgets the game's line.
// PadFilter keeps the gripping hand's stick and the D-pad from the game (move_screen).

#pragma once

#include "vr/frame_hooks.h"
#include "vr/menu/toast_fit.h"
#include "vr/shell/screen_rig.h"
#include "frame_xr/immersive_names.h"

#include <cstdint>
#include <functional>
#include <string>

namespace PSXR::VR
{
class ScreenGrab
{
public:
    /// The game's placement file's folder (its per-game lines); empty: nothing saved.
    void SetDirectory(const std::string& dir);
    /// The game running now (its per-game key; empty: none). A new game starts at its saved
    /// place, else at the settings' (FrameOverlay::screen_move).
    void SetGame(const std::string& key);
    /// Each frame (the XR thread): `holding_allowed` false (the window is up, Immersive, no game)
    /// lets go. `busy`: that hand's beam is on the menu, which its grip moves. `toast` shows Azahar's answers; `curve` steps Screen Curve (-1, +1) and returns
    /// its toast ("" none).
    void Update(const FrameInput& in, bool holding_allowed, const std::array<bool, 2>& busy,
                FrameOverlay* out,
                const std::function<void(const std::string&, FrameXr::ToastTime)>& toast,
                const std::function<std::string(int)>& curve);
    /// Reset Position: back to the settings' place; the game's line goes.
    void Reset();
    bool Holding() const { return dragging; }
    /// The hand that holds it (0 left, 1 right; -1 none).
    int HoldingHand() const { return dragging ? drag_hand : -1; }
    /// The mapper's cursor while it holds the screen: the dot where its beam meets it (LOCAL).
    bool Cursor(XrPosef* at, float* size_m) const {
        *at = cursor;
        *size_m = cursor_m;
        return dragging && cursor_shown;
    }

private:
    void Save(const char* why);
    void WriteFile();
    uint64_t Title() const;

    std::string dir, key;
    bool key_changed = false;
    FrameXr::Input::ScreenRig::PlacementFile file;
    bool file_read = false;
    // The drag (mapper.cpp).
    std::array<bool, 2> grip_down{};
    std::array<bool, 2> grip_was_down{};
    bool dragging = false;
    int drag_hand = -1;
    FrameXr::Input::Vec3f grab_offset;
    XrPosef cursor{{0, 0, 0, 1}, {0, 0, 0}};
    float cursor_m = 0.0f;
    bool cursor_shown = false;
    bool reanchor = false;
    // Where the screen is (in the anchor's frame, as saved) while held, and its scale (its height in metres: 1 m at 1).
    FrameXr::Input::Posef pose;
    float scale = 1.0f;
    /// Azahar VR's resize toast (Names::ScreenSizeToast, at the World Scale toast's rate): the
    /// size at the grab, and when its toast last changed.
    float grab_scale = 0.0f;
    FrameXr::Immersive::Names::WorldScaleToastGate size_toast;
    bool moved = false; ///< a grip or the file placed it (else the settings' place)
    FrameXr::Input::ScreenRig::DpadNudger nudger;
    int64_t last_ns = 0;
};
}  // namespace PSXR::VR
