// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-controls: Edit Controls, the remap half of Azahar VR's MenuPanel
// (src/frame_xr/menu_panel.cpp, c00087c07: BeginEdit 877, EditChanged 943, EditInput 1006, the
// Click cases 3712-3742, Frame's A and B 4369-4512) over PSXR's one mapping (vr/input/bindings.h,
// the table the game, the Qt Edit Controls page and the Controls tab's picture read), with
// ControlsEdit (Boto VR's PadEdit) as the state machine in place of Azahar's Remap. Azahar's page
// draws it (tab_menu.cpp DrawEditControls, vr_shared 0011: MenuModel::edit_pad); the drawing is
// the game's controller (padart).

#pragma once

#include <string>

#include "frame_xr/input/input_frame.h"
#include "frame_xr/menu/tab_menu.h"
#include "vr/controls/controls_page.h"
#include "vr/input/controls_edit.h"
#include "vr/shared_menu/menu_host.h"

namespace frame_xr::ui {
struct Canvas;
}

namespace PSXR::VR::SharedMenu {

/// The InputFrame as PadFilter's two hands (vr_shell.cpp's Controllers): Frame: A, B, X, Y and
/// Menu on the right, View and the D-Pad on the left. Quest: X, Y and Menu on the left.
Input::ControllerState ControllersOf(const FrameXr::Input::InputFrame& f, UI::Profile profile);

class EditControls {
public:
    bool Editing() const {
        return editing;
    }
    /// A chip waits for a press: the controllers' buttons are its, not the menu's.
    bool Listening() const {
        return editing && edit.IsListening();
    }

    /// MenuPanel::Click's Edit Controls cases (and TabButton, which ends it); true when `t` was
    /// its own. `scope`: the Controls tab's (1 Per-Game: the game's own table).
    bool Click(Menu::Target t, SettingsStore& store, const HostState& host, int scope);
    /// MenuPanel::EditInput: a frame of the controllers while a chip listens. `on_cancel`: the
    /// beam is on Cancel (its trigger or A cancels).
    void Frame(SettingsStore& store, const HostState& host, const FrameXr::Input::InputFrame& in,
               bool have_input, float dt, bool on_cancel);
    /// B while editing, not listening: leaves Edit Controls (Azahar's B).
    void Back();
    /// MenuPanel::Close, a tab, the game gone: Edit Controls ends (remap.Done).
    void Done();
    /// After BuildModel, each frame: the page's chips (MenuModel::edit_pad), the device row, Share
    /// Buttons and MenuView::remap. Ends the edit when the game or its controller changed.
    void Fill(const SettingsStore& store, const HostState& host, Menu::MenuModel& model,
              Menu::MenuView& view);

    /// PSXR_MENU_PLACES: the page's part of the key ("/e1.-1": editing, the chip listening) and a
    /// chip's or device's name ("Chip Cross"); "" for other targets.
    std::string PageKey() const;
    std::string PlaceName(const Menu::Target& t, const Menu::MenuModel& model) const;

private:
    /// The table of the device whose page shows (`profile`: the headset's).
    Input::Profile DeviceProfile() const {
        return device.empty() ? profile : Input::Profile::Gamepad;
    }
    /// Its chip `t` in its own buttons' names.
    std::string Describe(Input::PadTarget t, const Input::Bindings& bindings) const;
    std::vector<Input::PadTarget> Targets() const;
    void Begin(const SettingsStore& store, const HostState& host, int scope);
    Input::Bindings Read(const SettingsStore& store) const;
    void Write(SettingsStore& store, const char* what);

    Input::ControlsEdit edit;
    bool editing = false;
    Input::Profile profile = Input::Profile::Frame;
    Input::PadFamily family = Input::PadFamily::DualShock;
    UI::Console console = UI::Console::None;
    /// The gamepad whose page shows, by its kind (gamepad_store.h GamepadKey); "" the headset's
    /// controllers. `pad`: one of that kind, for its names.
    std::string device;
    Input::GamepadState pad;
    std::string game; ///< the running game's key when it began
    bool own = false; ///< Per-Game: the game's own table
    uint32_t rev = 0;
    std::string chips_logged; ///< PSXR_MENU_PLACES
};

/// Azahar's TabMenu::SetEditPad for PSXR: the game's controller (`pad.kind`, read when the menu
/// draws, on the drawing's thread) with a line from each button to its chip, and each chip's
/// glyph.
void SetEditPadArt(Menu::TabMenu& menu, frame_xr::ui::Canvas& canvas,
                   const Controls::PadPicture& pad);

} // namespace PSXR::VR::SharedMenu
