// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-files: Azahar VR's game keyboard over the in-game menu (src/frame_xr/swkbd.h and
// swkbd_panel.{h,cpp}, c00087c07), function by function, on PSXR's side. Azahar's Games tab asks
// for it to search (Search, the search chip) and its Cheats segment to add a cheat (a name, then
// the code): Spec::over_menu, so it shows over the open menu, in the menu's place and on its
// texture, until a button answers or the menu closes. The keyboard's content and drawing are
// Azahar's, shared (vr_shared frame_xr/menu/swkbd_model.h, swkbd_view.h). A physical keyboard
// (USB or Bluetooth) types into it while it is open, as in Azahar (phys_keyboard.h).
//
// Azahar's game keyboard also answers the 3DS's software keyboard applet; PSXR's games have none,
// so only the menu asks here.

#pragma once

#include <array>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "frame_xr/input/geometry.h"
#include "frame_xr/input/input_frame.h"
#include "frame_xr/menu/grid_focus.h"
#include "frame_xr/menu/swkbd_model.h"
#include "vr/input/gamepads.h"

namespace FrameXr::Input {
class PhysicalKeyboards;
}

namespace PSXR::VR::SharedMenu {

namespace Fx = FrameXr::Input;
namespace Swkbd = FrameXr::Swkbd;

/// Azahar's SwkbdOutcome.
struct SwkbdOutcome {
    /// False: VR ended before an answer.
    bool shown = false;
    std::string text;
    uint8_t button = 0;
};

/// Azahar's OpenGameKeyboard: any thread; `done` is called once, on the XR thread (or the caller's
/// when it is replaced or cancelled), with the answer. False (and `done` never called): no VR.
bool OpenGameKeyboard(Swkbd::Spec spec, std::function<void(const SwkbdOutcome&)> done);
/// The keyboard is open (waiting for an answer). Any thread.
bool GameKeyboardOpen();
/// The open keyboard was asked for by the in-game menu (Spec::over_menu). Any thread.
bool GameKeyboardOverMenu();
/// Closes the keyboard from outside with its cancel button, or, with `fallback`, as not shown (VR
/// ended). Any thread.
void CancelGameKeyboard(bool fallback = false);
/// The menu closed: a keyboard it asked for closes too, as with its Cancel button. False: none
/// was open. Any thread.
bool CancelMenuKeyboard();
/// PSXR: the shell runs (Azahar's VrShowing): OpenGameKeyboard answers false without one.
void SetGameKeyboardHost(bool showing);

/// Azahar's SwkbdPanel on PSXR's overlay seam: the shell uploads its drawing to the menu's image
/// and shows it at the menu's quad.
class SwkbdPanel {
public:
    explicit SwkbdPanel(float px_per_dp);
    ~SwkbdPanel();
    SwkbdPanel(const SwkbdPanel&) = delete;
    SwkbdPanel& operator=(const SwkbdPanel&) = delete;

    int TextureWidth() const {
        return tex_w;
    }
    int TextureHeight() const {
        return tex_h;
    }

    /// XR thread, each frame: takes a new request and the physical keys. True while a keyboard
    /// waits for an answer.
    bool Poll();
    /// XR thread: the keyboard shows here from now on, this wide (metres).
    void Place(const Fx::Posef& pose, float width_m);
    struct Output {
        const uint32_t* pixels = nullptr; ///< a new drawing (null: the last one stands)
        bool ready = false;               ///< a drawing of this placing has come: the quad shows
        std::array<std::optional<Fx::Vec3f>, 2> ends; ///< where the pointing beam meets it
        int active_hand = 1;
    };
    /// XR thread, each frame the keyboard shows: input, a redraw when anything changed. `gamepad`:
    /// what the gamepads hold: the D-pad and the left stick go over the keys, A presses, B deletes.
    void Frame(const Fx::InputFrame& in, bool have_input, int64_t now_ns, Output* out,
               const Input::MenuPad& gamepad = {});

    Fx::Posef Pose() const {
        return pose;
    }
    float Width() const {
        return width_m;
    }
    float Height() const {
        return width_m * Swkbd::kPanelH / Swkbd::kPanelW;
    }

private:
    struct Shared;
    void Finish(const Swkbd::Result& result);
    void LogPlaces();
    void Worker();

    float px_per_dp;
    int tex_w, tex_h;
    // XR thread.
    std::optional<Swkbd::Model> model;
    uint64_t request = 0; ///< the request on view
    Fx::Posef pose{{0, 0, 0, 1}, {0, 0, -1}};
    float width_m = 1.0f;
    int hover = -1;
    int pressed = -1;
    int press_hand = -1;
    std::array<bool, 2> trigger_down{};
    bool a_down = false, b_down = false;
    int active_hand = 1;
    float repeat_s = 0.0f; ///< Backspace held
    int pad_key = -1;      ///< the gamepads' key, -1 while a beam points
    bool pad_a = true, pad_b = true;
    FrameXr::Menu::Focus::DirRepeat pad_dir;
    float pad_beam_x = 0.0f, pad_beam_y = 0.0f;
    int64_t last_ns = 0;
    bool posted_any = false;
    uint64_t posted_rev = 0;
    int posted_hover = -1, posted_pressed = -1;
    uint64_t posted = 0, uploaded = 0;
    uint64_t place_seq = 0; ///< the first drawing posted since Place
    std::string places_logged; ///< PSXR_MENU_PLACES: the layout whose keys were logged last
    std::vector<uint32_t> front;

    /// Azahar's input2: the physical keyboards, read only while the keyboard is open.
    std::unique_ptr<FrameXr::Input::PhysicalKeyboards> keyboards;

    std::unique_ptr<Shared> shared;
    std::thread worker;
};

} // namespace PSXR::VR::SharedMenu
