// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: what a press on the VR menu does, after Boto VR's VrUi::Activate
// (Source/Core/VideoCommon/VR/FrameUI/VrUi.cpp, 51cf92b46c), without OpenXR or the emulator.

// The VR menu's behaviour: the beam's point and trigger, or a pad's D-Pad and buttons, change the
// MenuState; a setting is written to the settings store at once (WriteSetting, the Global or the
// game's own value as the tab's scope says), and whatever the host must do (save a state, start a
// game, close the menu) comes back as MenuEvents. One thread (the XR pacing thread in the host).

#pragma once

#include <string>
#include <vector>

#include "vr/menu/vr_menu.h"
#include "vr/settings_store.h"

namespace PSXR::VR::UI {

enum class MenuAction {
    Close,         ///< the menu closes (Continue, B on the Main page)
    QuickSave,
    QuickLoad,
    SaveSlot,      ///< index: 1 to 10
    LoadSlot,      ///< index: 1 to 10
    Restart,
    Screenshot,
    Analog,        ///< the DualShock's Analog button
    Home,          ///< the PSP's Home
    FastForward,
    Stop,          ///< Close Game
    SwitchToFlat,
    ResetPosition,
    PlayGame,      ///< path
    EditControls,  ///< Edit Controls opened: the host fills MenuState::edit
    EditChip,      ///< index: the chip to listen for
    EditCancel,
    EditReset,
    PadScope,      ///< index: 0 Global (the game's own controls go), 1 Per-Game
    SettingChanged, ///< index: the SettingId (already in the store)
};

struct MenuEvent {
    MenuAction action;
    int index = 0;
    std::string path;
};

/// What the host knows when the menu opens.
struct MenuContext {
    std::string game; ///< the per-game key's name (serial or path); empty: no game
    std::string title;
    Console console = Console::None;
    Profile profile = Profile::Frame;
    bool passthrough_ok = false;
    bool can_curve = true;
    bool can_flat = false;
    ThreeDCaps three_d; ///< host3d: the running core's 3D (Display's Immersive, 3D Conversion)
    FrameXr::Menu::GamesList games;
    std::string running; ///< the running game's path in `games`
};

/// One frame of the pad while the menu has it: presses (edges), not held state.
struct MenuPad {
    int dx = 0, dy = 0; ///< D-Pad (or a stick flick): -1, 0, 1
    bool a = false;     ///< act (on release, as Azahar)
    bool b = false;     ///< back
    int tab = 0;        ///< bumpers: -1 previous tab, 1 next
};

/// The controls the D-Pad can go to (all that do something; only a popup's while one is open).
bool PadFocusable(const MenuWidget& widget, bool popup);
/// The nearest focusable widget from `from` in a direction (VrMenu::Next's rule).
const MenuWidget* PadStep(const std::vector<MenuWidget>& widgets, const MenuWidget& from, int dx,
                          int dy);

class MenuController {
public:
    explicit MenuController(SettingsStore& store);

    void Open(const MenuContext& context);
    /// The store changed elsewhere (the Qt pages): read the values again.
    void Refresh();

    const MenuState& State() const {
        return m_state;
    }
    MenuState& MutableState() {
        return m_state;
    }
    const MenuContext& Context() const {
        return m_context;
    }

    /// The beam's point on the panel (dp; off the panel: x < 0) and whether its trigger is down.
    /// A press acts when it is let go over the same control (sliders follow while held).
    std::vector<MenuEvent> Pointer(float x, float y, bool pressed);
    std::vector<MenuEvent> Pad(const MenuPad& pad);
    /// What a press on `widget` does (`x`: where on it, dp, for segments and sliders).
    std::vector<MenuEvent> Activate(const MenuWidget& widget, float x);

    /// Goes to a tab (and its first page).
    void GoTo(MenuTab tab);
    /// The press that is down now was an answer (Edit Controls'): it does nothing when let go.
    void SwallowPress();

private:
    void ChangeSetting(const MenuWidget& widget, float x, std::vector<MenuEvent>* events);
    void Write(SettingId id, double value, std::vector<MenuEvent>* events);
    void ChoosePopup(int index, std::vector<MenuEvent>* events);
    void Back(std::vector<MenuEvent>* events);
    const MenuWidget* Focused(const std::vector<MenuWidget>& widgets) const;

    SettingsStore& m_store;
    MenuContext m_context;
    MenuState m_state;
    MenuItem m_down_item = MenuItem::None;
    int m_down_index = 0;
};

} // namespace PSXR::VR::UI
