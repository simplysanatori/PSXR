// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next: Azahar VR's in-game menu panel (src/frame_xr/menu_panel.h, c00087c07) on PSXR's
// side: the beams, the press, drag and release, the sticks, the Games tab's focus, B, the
// tooltip, and the drawing thread. Function by function from Azahar's MenuPanel (each says
// which); what a click does goes to menu_host.h and the shell, not to Azahar's Qt side.
// menu_panel.cpp pulls in 287 of Azahar's files, so it is not shared; tab_menu.cpp is.

#pragma once

#include <array>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "frame_xr/input/geometry.h"
#include "frame_xr/input/input_frame.h"
#include "frame_xr/menu/grid_focus.h"
#include "frame_xr/menu/list_scroll.h"
#include "frame_xr/menu/tab_menu.h"
#include "vr/controls/controls_page.h"
#include "vr/input/gamepads.h"
#include "vr/shared_menu/menu_edit.h"
#include "vr/shared_menu/menu_host.h"
#include "vr/shared_menu/menu_online.h"

namespace PSXR::VR::SharedMenu {

namespace Fx = FrameXr::Input;

class Panel {
public:
    /// `px_per_dp`: the texture's pixels a dp (Azahar's kPxPerDp is 1.75).
    Panel(SettingsStore& store, float px_per_dp);
    ~Panel();
    Panel(const Panel&) = delete;
    Panel& operator=(const Panel&) = delete;

    int TextureWidth() const {
        return tex_w;
    }
    int TextureHeight() const {
        return tex_h;
    }

    /// MenuPanel::Open and Resume: at `pose`, `width_m` wide, on `tab`.
    void Open(const Fx::Posef& pose, float width_m, Menu::Tab tab);
    /// MenuPanel::Close.
    void Close();
    /// MenuPanel::Resume: the menu again after the game keyboard over it (PSXR next-files).
    void Resume();
    bool IsOpen() const {
        return open;
    }
    Fx::Posef Pose() const {
        return pose;
    }
    void Move(const Fx::Posef& at) {
        pose = at;
    }
    float Width() const {
        return width_m;
    }
    float Height() const {
        return width_m * Menu::kPanelH / Menu::kPanelW;
    }

    /// What a frame leaves for the shell to draw.
    struct Output {
        const uint32_t* pixels = nullptr; ///< a new drawing (null: the last one stands)
        bool shown = false;               ///< a drawing of this opening has come
        std::array<std::optional<Fx::Vec3f>, 2> ends; ///< where each hand's beam meets the menu
        int active_hand = 1;
    };
    /// MenuPanel::Frame: input, a redraw when anything changed, the newest drawing. `gamepad`: what
    /// the gamepads hold (menu_pad.h).
    std::vector<Event> Frame(const HostState& host, const Fx::InputFrame& in, bool have_input,
                             int64_t now_ns, Output* out, const Input::MenuPad& gamepad = {});

    const Menu::MenuModel& Model() const {
        return model;
    }
    const Menu::MenuView& View() const {
        return view;
    }
    const Menu::MenuLayout& Layout() const {
        return layout;
    }
    int Scope() const {
        return scope;
    }
    /// PSXR next-controls: an Edit Controls chip waits for a press (the shell's Menu hold then
    /// closes nothing: Menu is a button to give).
    bool Listening() const {
        return edit_controls.Listening();
    }
    /// Draws the panel as it is now on this thread (tests and pictures).
    std::vector<uint32_t> DrawNow(Menu::MenuLayout* layout_out = nullptr) const;
    /// Tests: a click on `t` as a beam's release makes it (MenuPanel::Click).
    std::vector<Event> ClickForTest(const HostState& host, Menu::Target t);

private:
    struct Shared;
    void Click(Menu::Target t, const HostState& host, std::vector<Event>* events);
    bool GamesInput(const Fx::InputFrame& in, bool enabled, bool on_panel, float x, float y,
                    bool a_edge, const HostState& host, std::vector<Event>* events);
    void LoadAutosave(int i, std::vector<Event>* events); ///< the Autosave card's entry
    /// The gamepads' focus anywhere but on the Games tab's grid: `accept`, A was pressed.
    void PadFrame(const Input::MenuPad& gamepad, bool enabled, bool accept, const HostState& host,
                  int64_t now_ns, std::vector<Event>* events);
    void PadMove(Menu::Focus::Dir dir, const HostState& host, std::vector<Event>* events);
    void PadTab(int step, const HostState& host, std::vector<Event>* events);
    bool PadOnGames() const; ///< the Games tab's own focus has the gamepads
    bool GamesClick(Menu::Target t, const HostState& host, std::vector<Event>* events);
    void GamesAction(int item, std::vector<Event>* events);
    void GamesDownload(std::vector<Event>* events);
    void GamesTitleScroll(float dt);
    void Tooltip(Menu::Target hover, float dt);
    void LogPlaces();
    void LogPadFocus();
    /// The scroll of the list shown: its tab's, or the Graphics page's own (vr_shared 0180; the file
    /// browser over a page scrolls as its tab does).
    float& ListScroll();
    void Worker();

    SettingsStore& store;
    float px_per_dp;
    int tex_w, tex_h;
    // XR thread (MenuPanel's own members, those PSXR has).
    Fx::Posef pose{{0, 0, 0, 1}, {0, 0, -1}};
    float width_m = 1.0f;
    bool open = false;
    Menu::MenuModel model;
    Menu::MenuView view;
    /// The Controls tab's picture (Azahar's TabMenu::SetDiagram): the game's controller and what
    /// presses each button, as the Qt Edit Controls page draws it.
    Controls::PadPicture pad;
    Controls::PadPicture posted_pad;
    EditControls edit_controls; ///< PSXR next-controls: Azahar's remap half (menu_edit.cpp)
    OnlinePage online; ///< PSXR online: the Online tab (menu_online.cpp)
    OnlinePage::On online_on = OnlinePage::On::First; ///< another of its pages: from its top
    Menu::MenuLayout layout; ///< as last drawn
    int scope = 1;
    std::array<bool, 2> trigger_down{};
    bool a_down = false, b_down = false;
    int active_hand = 1;
    int press_hand = -1;
    Menu::Scrolling::StickScroll stick_scroll;
    Menu::Scrolling::BarPress bar_press;
    Menu::Scrolling::DragScroll list_drag;
    Menu::Focus::DirRepeat games_dir;
    bool games_shown = false;
    bool games_x_down = true;
    Menu::Target games_pointed;
    float games_pointed_s = 0.0f;
    float games_x = 0.0f, games_y = 0.0f;
    Menu::GamesTabModel games_seen;
    Menu::GamesView games_view_seen;
    // The gamepads (menu_pad.h)
    Input::MenuPad pad_was; ///< held last frame: a press is a rise
    Menu::Focus::DirRepeat pad_dir;
    int pad_repeats = 0;
    bool pad_shown = false; ///< the focus shows (a beam's press or move hides it)
    Menu::MenuLayout::Hit pad_at;
    Menu::Target pad_before_menu; ///< where it was as a drop-down menu opened
    Menu::Id pad_menu = Menu::Id::None;
    Menu::Focus::Dir pad_again = Menu::Focus::Dir::None; ///< a step waiting for the scrolled list
    int pad_tries = 0;
    uint64_t pad_posted = 0;
    float pad_beam_x = 0.0f, pad_beam_y = 0.0f; ///< the beam as a gamepad was last used
    int64_t pad_used_ns = 0;
    float press_s = 0.0f;
    Menu::Tab scroll_tab = Menu::Tab::Main;
    Menu::Page scroll_page = Menu::Page::Tabs;
    /// The page (and whether the file browser was over it) `layout` was drawn for: another one's end
    /// of the list doesn't cut this one's scroll.
    Menu::Page layout_page = Menu::Page::Tabs;
    bool layout_browser = false;
    /// The Graphics list's scroll from before the file browser, which has the tab's; back after it.
    std::optional<float> before_browser;
    bool browser_shown = false;
    float scroll_seen = 0.0f;
    Menu::Id rest_id = Menu::Id::None;
    int rest_index = -1;
    float rest_s = 0.0f;
    int64_t last_ns = 0;
    uint64_t posted = 0;
    uint64_t uploaded = 0;
    uint64_t open_seq = 0; ///< the first redraw of this opening
    bool posted_any = false;
    Menu::MenuModel posted_model;
    Menu::MenuView posted_view;
    std::optional<Menu::Target> posted_ring;
    std::vector<uint32_t> front;
    std::string places_logged; ///< PSXR_MENU_PLACES: the page whose places were logged last
    Menu::Target pad_logged;   ///< PSXR_MENU_PLACES: the gamepad's focus, as logged last
    std::string rows_logged;   ///< PSXR_MENU_PLACES: the rows shown, as logged last
    bool table_logged = false; ///< PSXR_MENU_PLACES: the table's rows, logged once
    void LogTooltip(Menu::Id id, int index) const;

    std::unique_ptr<Shared> shared;
    std::thread worker;
};

} // namespace PSXR::VR::SharedMenu
