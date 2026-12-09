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

#include "vr/menu/list_scroll.h"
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
    int dx = 0, dy = 0; ///< the Games tab's focus: D-Pad or left stick (Focus::DirRepeat), -1, 0, 1
    bool a = false;     ///< act on the Games tab's focus (A with the beam off the panel)
    bool b = false;     ///< back
    int tab = 0;        ///< unused on the headset (Azahar VR's menu has no tab buttons); tests
};

/// The pointing hand's beam this frame (Azahar VR menu_panel.cpp MenuPanel::Frame, "The beams").
struct MenuBeam {
    bool aimed = false;     ///< the beam meets the panel's plane
    bool in_bounds = false; ///< ...inside the panel
    float x = 0.0f, y = 0.0f; ///< where (dp from the top left)
    bool press = false;     ///< its trigger, or A, went down this frame
    bool held = false;      ///< the trigger or A that pressed is still down
    float dt = 0.0f;        ///< s since the last frame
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

    /// Azahar VR's press, drag and release (menu_panel.cpp): a press acts when let go over the
    /// same control; a press that moves past the slop drags the list instead (and flings); the
    /// scrollbar's thumb follows the beam and its track pages; sliders follow while held.
    std::vector<MenuEvent> Beam(const MenuBeam& beam);
    /// A press is held (the shell keeps its hand as the beam).
    bool Pressing() const {
        return m_pressing;
    }
    /// Azahar VR's sticks: either stick scrolls the list shown (the larger push; on the Games tab
    /// only the right one, the left one moves its focus), a fling coasts, the Games tab rests on
    /// a row's edge. Once per frame.
    void Sticks(float left_y, float right_y, float dt);
    /// Beam() for tests and the desktop: `pressed` held or not, no time.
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
    // Azahar VR's list scrolling (menu/list_scroll.h), for the list shown.
    bool m_pressing = false;
    bool m_slider = false; ///< the press is on a slider: it follows the beam
    float m_press_s = 0.0f;
    FrameXr::Menu::Scrolling::StickScroll m_stick_scroll;
    FrameXr::Menu::Scrolling::DragScroll m_list_drag;
    FrameXr::Menu::Scrolling::BarPress m_bar_press;
    int m_scroll_list = -1; ///< which list the scroll state is for (tab, section)
    float m_scroll_seen = 0.0f;
};

} // namespace PSXR::VR::UI
