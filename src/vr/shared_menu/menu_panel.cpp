// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next: Azahar VR's MenuPanel (src/frame_xr/menu_panel.cpp, c00087c07), the parts PSXR's
// rows use, function by function. Left out with the rows they serve: the Homebrew and Angel's
// Aim tabs, Optimize, the keyboard, the menu sounds (PLAN-2: later). Edit Controls (remap) is
// menu_edit.cpp's, the Mods tab menu_mods.cpp's.

#include "vr/shared_menu/menu_panel.h"

#include <algorithm>
#include <utility>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "frame_xr/menu/games_tab.h"
#include "frame_xr/menu/md3.h"
#include "vr/log.h"
#include "vr/post/post_shaders.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"
#include "vr/shared_menu/menu_keyboard.h"
#include "vr/shared_menu/menu_rows.h"
#include "vr/shared_menu/menu_mods.h"
#include "vr/shared_menu/menu_pad.h"
#include "vr/stereo/immersive_window.h"

namespace PSXR::VR::SharedMenu {

namespace {

using Menu::Id;
using Menu::Target;

constexpr float kPress = 0.55f, kLetGo = 0.40f; ///< trigger hysteresis (Azahar's)
constexpr float kTooltipRest = 0.6f;            ///< seconds (Azahar's, owner option A)

constexpr const char* kTabNames[] = {"Main",     "Position", "Stats",    "Controls",
                                     "Mods",     "Homebrew", "Settings", "Games",
                                     "Online"}; // PSXR online: Tab::Host
static_assert(std::size(kTabNames) == static_cast<std::size_t>(Menu::Tab::Count));

// PSXR next-files: Azahar's g_games.search (menu_panel.cpp SetGamesSearch): the Games tab's
// search, set by its keyboard's answer.
std::mutex g_search_mutex;
std::string g_search;

void SetGamesSearch(const std::string& text) {
    std::scoped_lock lock{g_search_mutex};
    g_search = text;
    VR_LOG_INFO("menu: Games search: \"%s\"", text.c_str());
}

/// Every button held: nothing is a press until it was let go.
constexpr Input::MenuPad kAllHeld{true, true, true, true, true, true, true, true, true, true, true, {}};

std::string GamesSearchText() {
    std::scoped_lock lock{g_search_mutex};
    return g_search;
}

} // namespace

namespace {

/// The Controls picture's area. Azahar keeps Edit Controls' column free all the way down
/// (tab_menu.cpp: the area ends 12 dp left of the button, which sits 24 to 72 dp under the
/// picture's top at the pane's right): its 3DS pictures are about as tall as wide. PadArt's
/// callouts need the pane's width (pads.py drew them for 672 dp), so the picture goes under the
/// button and takes the column. Only with one Controls section (PSXR's: no Pointing or Motion);
/// with more the button is beside the pages, over the picture, and the area is the pane's width.
Menu::Rect PadPictureArea(const Menu::Kit& kit, const Menu::Rect& area, float panel_w) {
    const float edit_w =
        std::min(200.0f, kit.TextWidth(Menu::Type::Label, Menu::LabelFor(Id::EditControls)) + 82.0f);
    const float right = area.x1 + 12.0f + edit_w; // the button's right end, the pane's text edge
    if (right > panel_w) {
        return area;
    }
    return {area.x0, area.y0 + 72.0f + 8.0f, right, area.y1};
}

/// Azahar's TabMenu::SetDiagram for PSXR: the Controls tab's picture is the game's controller
/// with what presses each button (PadArt, as the Qt Edit Controls page draws it). `pad` and
/// `canvas` are read when the menu draws, on the drawing's thread.
void SetPadDiagram(Menu::TabMenu& menu, frame_xr::ui::Canvas& canvas,
                   const Controls::PadPicture& pad) {
    menu.SetDiagram([&canvas, &pad, drawn = Controls::PadPicture{}](
                        Menu::Kit& kit, const Menu::Rect& given, int page) mutable {
        if (page != 0 || !pad.shown) {
            return;
        }
        const Menu::Rect area =
            PadPictureArea(kit, given, static_cast<float>(canvas.w) / kit.Px());
        UI::DrawPad(&kit, &canvas, area, pad.kind, pad.labels);
        if (!(drawn == pad)) { // once a controller and its bindings: what the menu shows
            drawn = pad;
            int callouts = 0;
            for (const std::string& label : pad.labels.text) {
                callouts += label.empty() ? 0 : 1;
            }
            // pads.py's checks on the drawing as laid out here (gates.py fails any).
            std::string problems;
            for (const std::string& p : UI::CheckPadLayout(
                     &kit, area, {area.x0 - 8.0f, area.y0 - 8.0f, area.x1 + 8.0f, area.y1 + 8.0f},
                     pad.kind, pad.labels)) {
                problems += (problems.empty() ? "" : "; ") + p;
            }
            VR_LOG_INFO("menu: the Controls picture: %s, %d callouts (%s: %s), %.0fx%.0f dp, "
                        "the controller at %.2f dp a unit; layout: %s",
                        pad.kind == UI::PadKind::Psp ? "PSP" : "DualShock", callouts,
                        UI::PadActionOf(pad.kind, UI::PadControl::Cross),
                        pad.labels[UI::PadControl::Cross].c_str(), area.W(), area.H(),
                        UI::PadScale(&kit, area, pad.kind, pad.labels),
                        problems.empty() ? "fine" : problems.c_str());
        }
    });
}

} // namespace

// MenuPanel::Shared: what the drawing thread and the XR thread share.
struct Panel::Shared {
    std::mutex mutex;
    std::condition_variable cv;
    bool quit = false;
    bool job = false;
    uint64_t job_seq = 0;
    Menu::MenuModel job_model;
    Menu::MenuView job_view;
    Controls::PadPicture job_pad;
    std::optional<Menu::Target> job_ring; ///< the gamepads' focus
    uint64_t done_seq = 0;
    std::vector<uint32_t> pixels;
    Menu::MenuLayout layout;
    Menu::Page layout_page = Menu::Page::Tabs;
    bool layout_browser = false;
};

Panel::Panel(SettingsStore& store_, float px_per_dp_)
    : store{store_}, px_per_dp{px_per_dp_},
      tex_w{static_cast<int>(std::lround(Menu::kPanelW * px_per_dp_))},
      tex_h{static_cast<int>(std::lround(Menu::kPanelH * px_per_dp_))},
      shared{std::make_unique<Shared>()} {
    worker = std::thread([this] { Worker(); });
}

Panel::~Panel() {
    {
        std::scoped_lock lock{shared->mutex};
        shared->quit = true;
    }
    shared->cv.notify_all();
    if (worker.joinable()) {
        worker.join();
    }
}

// MenuPanel::Open, then Resume.
void Panel::Open(const Fx::Posef& at, float width, Menu::Tab tab) {
    pose = at;
    width_m = width;
    open = true;
    view.tab = tab;
    view.page = Menu::Page::Tabs;
    // Per-Game every time the menu opens (Azahar's owner rule); BuildModel makes it Global when
    // no game runs.
    scope = Menu::OpeningScope(true);
    view.hover = view.pressed = {};
    view.open_menu = view.tooltip = view.dragging = Id::None;
    view.tooltip_index = -1;
    pad_shown = false;
    pad_at = {};
    // Resume
    press_hand = -1;
    rest_id = Id::None;
    view.pressed = {};
    bar_press.End();
    list_drag.Cancel();
    stick_scroll.Reset();
    // Buttons held from opening (Menu, a trigger, B) click nothing until let go.
    a_down = b_down = true;
    pad_was = kAllHeld;
    trigger_down = {true, true};
    posted_any = false;
    open_seq = posted + 1;
    places_logged.clear();
    VR_LOG_INFO("menu: opened on the %s tab", kTabNames[static_cast<int>(tab)]);
}

// MenuPanel::Resume: back from what showed over the menu (PSXR next-files: the game keyboard),
// the menu as it was; buttons held from there click nothing until let go, and the image shows the
// menu again once a new drawing is in it (MenuPanel::Forget).
void Panel::Resume() {
    press_hand = -1;
    rest_id = Id::None;
    view.pressed = {};
    bar_press.End();
    list_drag.Cancel();
    stick_scroll.Reset();
    a_down = b_down = true;
    pad_was = kAllHeld;
    trigger_down = {true, true};
    posted_any = false;
    open_seq = posted + 1;
    places_logged.clear();
}

// ---- The gamepads (menu_pad.h) ----

namespace {

/// The focus as Azahar draws the Games tab's (games_tab.cpp FocusRing).
void DrawPadRing(Menu::Kit& kit, const Menu::MenuLayout& layout, const std::optional<Target>& ring) {
    if (!ring) {
        return;
    }
    for (auto h = layout.hits.rbegin(); h != layout.hits.rend(); ++h) {
        if (h->t == *ring) {
            const Menu::Rect r{h->r.x0 - 1.0f, h->r.y0 - 1.0f, h->r.x1 + 1.0f, h->r.y1 + 1.0f};
            kit.Stroke(r, std::min(12.0f, r.H() * 0.5f), 3.0f, Menu::Tok::kPrimary);
            return;
        }
    }
}

} // namespace

bool Panel::PadOnGames() const {
    return view.tab == Menu::Tab::Games && model.notice.kind == Menu::ModsDialogKind::None;
}

void Panel::PadTab(int step, const HostState& host, std::vector<Event>* events) {
    const auto tabs = Menu::RailTabs(model);
    const auto now = std::find(tabs.begin(), tabs.end(), view.tab);
    const int i = static_cast<int>(now - tabs.begin()) + step;
    if (now != tabs.end() && i >= 0 && i < static_cast<int>(tabs.size())) {
        Click({Id::TabButton, static_cast<int>(tabs[static_cast<std::size_t>(i)])}, host, events);
    }
}

void Panel::PadMove(Menu::Focus::Dir dir, const HostState& host, std::vector<Event>* events) {
    using Menu::Focus::Dir;
    const auto hits = PadTargets(layout, model, view);
    if (hits.empty()) {
        return;
    }
    if (PadFind(hits, pad_at.t) < 0) { // it went (another page): the nearest
        pad_at = hits[static_cast<std::size_t>(PadNearest(hits, pad_at.r.Cx(), pad_at.r.Cy()))];
        return;
    }
    // A slider: left and right change it, faster when held
    const RowEntry* row = pad_at.t.id != Id::TabButton ? FindRow(pad_at.t.id) : nullptr;
    if (row && row->kind == Kind::Slider && (dir == Dir::Left || dir == Dir::Right)) {
        const Menu::SliderRange r = Menu::SliderFor(pad_at.t.id);
        const float step = r.step * (pad_repeats >= 8 ? 5.0f : 1.0f) * (dir == Dir::Left ? -1.0f : 1.0f);
        const int was = CurrentValue(store, host, scope, pad_at.t.id);
        const int value = static_cast<int>(std::lround(std::clamp(static_cast<float>(was) + step, r.min, r.max)));
        if (value != was) {
            SetSetting(store, host, scope, pad_at.t.id, value, events);
        }
        return;
    }
    const int next = PadStep(hits, pad_at, dir, static_cast<int>(view.tab));
    // Up and down in a list longer than it shows: it scrolls along
    const Menu::Rect& list = layout.bar.list;
    const auto listed = [&list](const Menu::Rect& r) { return list.Contains(r.Cx(), r.Cy()); };
    const float turn = dir == Dir::Down ? 1.0f : dir == Dir::Up ? -1.0f : 0.0f;
    if (turn != 0.0f && layout.bar.Valid() && !layout.scroll_locked && view.open_menu == Id::None &&
        pad_at.t.id != Id::TabButton) {
        float& s = ListScroll();
        const float to = std::clamp(s + turn * layout.scroll_step, 0.0f, layout.max_scroll);
        const Menu::Rect* at = next >= 0 ? &hits[static_cast<std::size_t>(next)].r : nullptr;
        const bool from_list = listed(pad_at.r);
        if (from_list && (!at || !listed(*at)) && std::fabs(to - s) > 0.5f) {
            s = to;
            if (pad_tries < 12) { // rows without anything to click come between
                pad_again = dir;
                pad_posted = posted;
            }
            return;
        }
        if (at && listed(*at) &&
            (dir == Dir::Down ? at->y1 > list.y1 - 4.0f : at->y0 < list.y0 + 4.0f)) {
            s = to; // cut at the list's edge: the rest of it too
        }
    }
    if (next >= 0) {
        pad_at = hits[static_cast<std::size_t>(next)];
    }
}

void Panel::PadFrame(const Input::MenuPad& gamepad, bool enabled, bool accept, const HostState& host,
                     int64_t now_ns, std::vector<Event>* events) {
    using Menu::Focus::Dir;
    const Dir held = gamepad.up      ? Dir::Up
                     : gamepad.down  ? Dir::Down
                     : gamepad.left  ? Dir::Left
                     : gamepad.right ? Dir::Right
                                     : Dir::None;
    const Dir dir = pad_dir.Update(enabled, held, gamepad.stick[0][0], gamepad.stick[0][1], now_ns);
    const bool any = held != Dir::None || std::hypot(gamepad.stick[0][0], gamepad.stick[0][1]) >
                                              Menu::Focus::DirRepeat::kStickOff;
    if (!any) {
        pad_repeats = 0;
    }
    if (!enabled) {
        pad_again = Dir::None;
        return;
    }
    const bool drawn = uploaded == posted && layout_page == view.page;
    // A drop-down menu: its value as it opens, the row again as it closes
    if (view.open_menu != pad_menu && drawn) {
        const auto hits = PadTargets(layout, model, view);
        Target t = pad_before_menu;
        if (view.open_menu != Id::None) {
            if (pad_menu == Id::None) {
                pad_before_menu = pad_at.t;
            }
            t = {view.open_menu, FindRow(view.open_menu) ? CurrentValue(store, host, scope, view.open_menu) : 0};
        }
        pad_menu = view.open_menu;
        if (const int i = PadFind(hits, t); i >= 0) {
            pad_at = hits[static_cast<std::size_t>(i)];
        }
    }
    if (drawn && pad_shown) { // where it is now (the list scrolled), or the nearest to where it was
        const auto hits = PadTargets(layout, model, view);
        int i = PadFind(hits, pad_at.t);
        if (i < 0) {
            i = PadNearest(hits, pad_at.r.Cx(), pad_at.r.Cy());
        }
        if (i >= 0) {
            pad_at = hits[static_cast<std::size_t>(i)];
        }
    }
    if ((dir != Dir::None || accept) && !pad_shown) { // the first press shows it
        pad_shown = true;
        pad_again = Dir::None;
        const auto hits = PadTargets(layout, model, view);
        if (PadFind(hits, pad_at.t) < 0) {
            if (const int i = PadNearest(hits, Menu::kPanelW * 0.4f, Menu::kPanelH * 0.25f); i >= 0) {
                pad_at = hits[static_cast<std::size_t>(i)];
            }
        }
        return;
    }
    if (dir != Dir::None) {
        pad_again = Dir::None;
        pad_tries = 0;
        PadMove(dir, host, events);
        pad_repeats++;
    } else if (pad_again != Dir::None && uploaded == posted && uploaded > pad_posted) {
        pad_tries++;
        PadMove(std::exchange(pad_again, Dir::None), host, events);
    }
    if (accept && pad_shown && drawn && PadFind(PadTargets(layout, model, view), pad_at.t) >= 0) {
        Click(pad_at.t, host, events);
    }
}

// MenuPanel::Close.
void Panel::Close() {
    if (!open) {
        return;
    }
    open = false;
    edit_controls.Done(); // MenuPanel::Close's remap.Done
    view.open_menu = view.dragging = Id::None;
    press_hand = -1;
    bar_press.End();
    list_drag.Cancel();
    VR_LOG_INFO("menu: closed");
}

// MenuPanel::Click, for PSXR's rows and actions.
void Panel::Click(Target t, const HostState& host, std::vector<Event>* events) {
    const auto ask = [events](Action a, int index = 0) { events->push_back({a, index, {}, {}}); };
    // A click anywhere but on the open menu's items closes it (and does nothing else).
    if (view.open_menu != Id::None) {
        const Id menu = view.open_menu;
        view.open_menu = Id::None;
        // PSXR next-controls: the Autosave card's list (Azahar's MenuCommand::LoadAutosave, the
        // entry as drawn). Its items are Id::AutosaveEntry, which Azahar's own check below
        // (t.id == menu) never matches at c00087c07.
        if (menu == Id::AutosaveCard && t.id == Id::AutosaveEntry && t.index >= 0) {
            LoadAutosave(t.index, events);
            return;
        }
        if (t.id == menu && t.index >= 0) {
            if (menu == Id::ScopeMore && t.index == 0) {
                for (const Id id : Menu::GameValueRows(model, view.tab, view.section,
                                                       view.mods_segment, view.page)) {
                    UseGlobal(store, host, id, events);
                }
            } else if (menu == Id::GamesSort) {
                view.games.sort = static_cast<Menu::GamesSort>(t.index);
            } else if (menu == Id::GameOption) {
                GamesAction(t.index, events);
            } else {
                SetSetting(store, host, scope, menu, t.index, events);
                // PSXR next-files: Custom with no file picked yet opens the shader browser (Azahar's)
                const std::vector<int> shaders = Menu::ShadersFor(model.core);
                if (menu == Id::Shader && t.index >= 0 && t.index < static_cast<int>(shaders.size()) &&
                    shaders[static_cast<std::size_t>(t.index)] == static_cast<int>(Post::PostShaderId::Custom) &&
                    model.custom_shader.empty()) {
                    VR_LOG_INFO("menu: Shader = Custom (opening shader browser)");
                    OpenFileBrowser(Menu::ZipTarget::Shaders, scope != 0, {});
                }
            }
        }
        return;
    }
    if (t.index == Menu::kLabelIndex || t.index == Menu::kMenuAreaIndex) {
        return;
    }
    if (t.id == Id::TabButton) {
        VR_LOG_INFO("menu: %s tab",
                    kTabNames[std::clamp(t.index, 0, static_cast<int>(std::size(kTabNames)) - 1)]);
    } else {
        VR_LOG_INFO("menu: %s%s", Menu::LabelFor(t.id).c_str(),
                    t.index >= 0 ? (" (" + std::to_string(t.index) + ")").c_str() : "");
    }
    // PSXR covers: the question over the menu (Azahar's notice) takes its buttons first
    // (PSXR next-memory: and its third button, Azahar's DialogExtra: 2)
    if (model.notice.kind != Menu::ModsDialogKind::None &&
        (t.id == Id::DialogConfirm || t.id == Id::DialogCancel || t.id == Id::DialogExtra)) {
        events->push_back({Action::NoticeAnswer,
                           t.id == Id::DialogExtra ? 2 : t.id == Id::DialogConfirm ? 1 : 0, {}, {}});
        model.notice = {}; // until the host's next
        return;
    }
    if (t.id == Id::DownloadThumbnails) {
        GamesDownload(events);
        return;
    }
    if (online.Click(t)) { // PSXR online: the Online tab (menu_online.cpp)
        return;
    }
    if (edit_controls.Click(t, store, host, scope)) { // Edit Controls (menu_edit.cpp)
        return;
    }
    // PSXR next-files: Custom Shader and Import Lossless.dll open Install from Zip's browser
    // (Azahar's, in the mods service)
    if (t.id == Id::BrowseShader || t.id == Id::ImportLosslessDll) {
        before_browser = view.scroll[static_cast<std::size_t>(view.tab)];
        view.scroll[static_cast<std::size_t>(view.tab)] = 0.0f;
        std::string current;
        if (t.id == Id::BrowseShader) {
            current = StringFor(store, scope != 0 ? host.game : "", Keys::kCustomShader, "");
        }
        OpenFileBrowser(t.id == Id::ImportLosslessDll ? Menu::ZipTarget::LosslessDll : Menu::ZipTarget::Shaders,
                        scope != 0, current);
        return;
    }
    if (GamesClick(t, host, events) || ModsClick(t, model, view, events)) { // menu_mods.cpp
        return;
    }
    switch (t.id) {
    case Id::TabButton:
        view.tab = static_cast<Menu::Tab>(t.index);
        view.page = Menu::Page::Tabs;
        break;
    case Id::Continue:
        ask(Action::Continue);
        break;
    case Id::QuickSave:
        ask(Action::QuickSave);
        break;
    case Id::QuickLoad:
        if (model.locked[static_cast<std::size_t>(t.id)] == Menu::Lock::None) { // Hardcore Mode
            ask(Action::QuickLoad);
        }
        break;
    case Id::SaveState:
        view.page = Menu::Page::SaveSlots;
        break;
    case Id::LoadState:
        if (model.locked[static_cast<std::size_t>(t.id)] == Menu::Lock::None) { // Hardcore Mode
            view.page = Menu::Page::LoadSlots;
        }
        break;
    case Id::SlotsBack:
        view.page = Menu::Page::Tabs;
        break;
    case Id::More3dSettings: // the Graphics section's pages (vr_shared 0180)
    case Id::PictureSettings:
    case Id::PerformanceSettings:
        view.page = Menu::PageOf(t.id);
        break;
    case Id::Slot:
        ask(view.page == Menu::Page::SaveSlots ? Action::SaveSlot : Action::LoadSlot, t.index);
        view.page = Menu::Page::Tabs;
        break;
    // PSXR next-controls: Load State's Autosave card (Azahar's): Keep 1 (or the only one so far)
    // loads it, more open the list
    case Id::AutosaveCard:
        if (model.autosaves.size() == 1) {
            LoadAutosave(0, events);
        } else if (model.autosaves.size() > 1) {
            view.open_menu = Id::AutosaveCard;
        }
        break;
    case Id::AutosaveSettings: // "Autosave: Off": the Saves rows
        view.tab = Menu::Tab::Settings;
        view.page = Menu::Page::Tabs;
        view.section = Menu::SettingsSection::General;
        view.scroll[static_cast<std::size_t>(Menu::Tab::Settings)] =
            static_cast<float>(Menu::RowsBefore(Id::SavesHeader, Menu::SettingsSection::General,
                                                model)) *
            Menu::kRowH;
        break;
    case Id::UndoLoad:
        ask(Action::UndoLoad);
        view.page = Menu::Page::Tabs;
        break;
    case Id::UseGlobal:
        if (t.index > 0 && t.index < Menu::kIdCount) {
            UseGlobal(store, host, static_cast<Id>(t.index), events);
        }
        break;
    case Id::Screenshot:
        ask(Action::Screenshot);
        break;
    case Id::Restart:
        ask(Action::Restart);
        break;
    case Id::OptimizePreset: // Azahar's: the menu closes, then it measures
        ask(Action::Optimize);
        break;
    case Id::SwitchToFlat:
        ask(Action::SwitchToFlat);
        break;
    case Id::AzaharWindow: // PSXR display: "PSXR's Window"
        ask(Action::Window);
        break;
    case Id::AboutApp: // PSXR next-picture: Azahar's MenuCommand::About
        ask(Action::About);
        break;
    case Id::MoreSettings: // Azahar's MenuCommand::MoreSettings
        ask(Action::MoreSettings);
        break;
    case Id::CloseGame:
        ask(Action::CloseGame);
        break;
    case Id::Scope: // the scope toggle (Global, Per-Game)
        if (t.index >= 0) {
            scope = std::clamp(t.index, 0, 1);
            VR_LOG_INFO("menu: scope: %s", scope ? "Per-Game" : "Global");
        }
        break;
    case Id::ScopeMore: // ⋮: Use Global Values for All
        view.open_menu = Id::ScopeMore;
        break;
    case Id::SettingsSection:
        if (t.index >= 0 && t.index < static_cast<int>(Menu::SettingsSection::Count) &&
            static_cast<Menu::SettingsSection>(t.index) != view.section) {
            view.section = static_cast<Menu::SettingsSection>(t.index);
            view.page = Menu::Page::Tabs;
            view.scroll[static_cast<std::size_t>(Menu::Tab::Settings)] = 0.0f;
        }
        break;
    case Id::ResetPosition: // Azahar's host.reset_position
        ask(Action::ResetPosition);
        break;
    case Id::FillView: // Azahar's host.fill_view
        if (model.locked[static_cast<std::size_t>(Id::FillView)] == Menu::Lock::None) {
            ask(Action::FillView);
        }
        break;
    case Id::ImmersiveOffsetReset: // Azahar's MenuSetting::ImmersiveOffsetReset
        ImmersiveWindow::WriteOffset(store, {});
        VR_LOG_INFO("menu: Immersive Offset = 0");
        break;
    case Id::HostConsoleButton: // Settings, Console: PS2's Analog (locked: only its tooltip)
        if (model.locked[static_cast<std::size_t>(Id::HostConsoleButton)] == Menu::Lock::None) {
            ask(Action::ConsoleButton);
        }
        break;
    default:
        // Azahar's Click for a row by its kind (menu_rows.h): a switch toggles, a segmented row
        // takes the choice's index, a menu button opens its menu (an item is SetSetting's, at
        // the top); a slider is written when it is let go (Update).
        if (const RowEntry* row = FindRow(t.id)) {
            switch (row->kind) {
            case Kind::Switch:
                SetSetting(store, host, scope, t.id,
                           CurrentValue(store, host, scope, t.id) != 0 ? 0 : 1, events);
                break;
            case Kind::Choice:
                if (t.index >= 0) {
                    SetSetting(store, host, scope, t.id, t.index, events);
                }
                break;
            case Kind::Menu:
                view.open_menu = t.id;
                break;
            case Kind::Action:
            case Kind::Slider:
                break;
            }
        }
        break;
    }
}

// PSXR next-controls: Azahar's LoadAutosave: the card's entry `i` as drawn (its id: the file and
// its time), so one replaced since is not loaded in its place.
void Panel::LoadAutosave(int i, std::vector<Event>* events) {
    const std::size_t at = static_cast<std::size_t>(i);
    VR_LOG_INFO("menu: Load Autosave %d", i + 1);
    events->push_back({Action::LoadAutosave, i,
                       at < model.autosaves.size() ? model.autosaves[at].id : std::string{}, {}});
    view.page = Menu::Page::Tabs;
}

// MenuPanel::GamesClick: the Games tab's part of Click; whether it was its own.
bool Panel::GamesClick(Target t, const HostState&, std::vector<Event>* events) {
    Menu::GamesView& v = view.games;
    switch (t.id) {
    case Id::TabButton:
        if (t.index == static_cast<int>(Menu::Tab::Games)) {
            Menu::GamesOpened(model.games, v);
        }
        return false;
    case Id::GameTile:
    case Id::GameOptions: // of the game as drawn, whatever the list is by now
        if (layout.games && t.index >= 0 &&
            t.index < static_cast<int>(layout.games->games.size())) {
            v.menu_game = layout.games->games[static_cast<std::size_t>(t.index)].path;
            v.menu_item = 0;
            v.menu_covers = false;
            if (t.id == Id::GameOptions) {
                view.open_menu = Id::GameOption;
            } else {
                GamesAction(static_cast<int>(Menu::GameAction::Play), events);
            }
        }
        return true;
    case Id::GameChip: {
        const auto chip = static_cast<Common::SystemFilter>(t.index);
        v.chip = chip == v.chip && !model.games.search.empty() ? Common::SystemFilter::All : chip;
        return true;
    }
    // PSXR next-files: Azahar's Search (the game keyboard over the menu), its chip's close glyph,
    // and Add Folder (Qt's folder dialog in PSXR's Window)
    case Id::GamesSearch:
    case Id::GamesSearchChip: {
        Swkbd::Spec spec;
        spec.hint = Menu::GamesProposed::kSearch;
        spec.max_length = 60;
        spec.buttons = {{"Cancel", 0, false}, {Menu::GamesProposed::kSearch, 1, true}};
        spec.initial = model.games.search;
        spec.over_menu = true;
        OpenGameKeyboard(std::move(spec), [](const SwkbdOutcome& o) {
            if (o.shown && o.button == 1) {
                SetGamesSearch(o.text);
            }
        });
        return true;
    }
    case Id::GamesSearchClear:
        SetGamesSearch({});
        return true;
    case Id::GamesAddFolder:
        events->push_back({Action::AddGameFolder, 0, {}, {}});
        return true;
    case Id::GamesSort:
        view.open_menu = Id::GamesSort;
        v.menu_item = static_cast<int>(v.sort);
        return true;
    default:
        return false;
    }
}

// MenuPanel::GamesAction: an item of a tile's Options. Without PSXR's Window (Android) PSXR leaves
// out Use My Own Image (no file picker there: vr_shared 0010), so Reset Cover is the fifth item.
void Panel::GamesAction(int item, std::vector<Event>* events) {
    using Menu::GameAction;
    const std::string& path = view.games.menu_game;
    auto action = static_cast<GameAction>(item);
    if (!view.games.menu_covers && action == GameAction::OwnImage && !HasWindow()) {
        action = GameAction::ResetCover;
    }
    if (view.games.menu_covers || action >= GameAction::AnotherCover) {
        if (!view.games.menu_covers && action == GameAction::AnotherCover) { // its own items next
            view.games.menu_covers = true;
            view.games.menu_item = 0;
            view.open_menu = Id::GameOption;
            return;
        }
        // Covers::CoverAction: Box, Title, Snap, None, Own, Reset
        const int cover = view.games.menu_covers               ? item
                          : action == GameAction::NoCover      ? 3
                          : action == GameAction::OwnImage     ? 4
                                                               : 5;
        view.games.menu_covers = false;
        VR_LOG_INFO("menu: cover %d for %s", cover, path.c_str());
        events->push_back({Action::GameCover, cover, path, {}});
        return;
    }
    if (action == GameAction::Favourite) {
        events->push_back({Action::FavouriteGame, 0, path, {}});
        return;
    }
    events->push_back({path == model.games.running ? Action::Continue : Action::PlayGame, 0, path,
                       {}});
}

// MenuPanel::GamesDownload: Settings' Download Thumbnails, for the games the Games tab shows.
void Panel::GamesDownload(std::vector<Event>* events) {
    std::string paths;
    if (model.games.list) {
        for (const int i : Menu::GamesShown(model.games, view.games)) {
            paths += model.games.list->games[static_cast<std::size_t>(i)].path + '\n';
        }
    }
    events->push_back({Action::DownloadThumbnails, 0, paths, {}});
}

// MenuPanel::GamesTitleScroll: the pointed at tile's cut title.
void Panel::GamesTitleScroll(float dt) {
    Menu::GamesView& v = view.games;
    Target at{};
    if (view.tab == Menu::Tab::Games && view.open_menu == Id::None) {
        at = v.focus.shown ? Menu::GamesFocused(model, view) : view.hover;
    }
    if (at.id == Id::GameOptions) {
        at.id = Id::GameTile;
    }
    games_pointed_s = at == games_pointed ? games_pointed_s + dt : 0.0f;
    games_pointed = at;
    v.title_scroll = 0.0f;
    for (const auto& [index, overflow] : layout.cut_titles) {
        if (at == Target{Id::GameTile, index}) {
            v.title_scroll = Menu::TitleScroll(games_pointed_s, overflow);
        }
    }
}

// MenuPanel::GamesInput: before the press, the left stick and the D-pad move the Games tab's
// focus and A presses it. Returns whether A was the focus's.
bool Panel::GamesInput(const Fx::InputFrame& in, bool enabled, bool on_panel, float x, float y,
                       bool a_edge, const HostState& host, std::vector<Event>* events) {
    namespace Focus = Menu::Focus;
    Menu::GamesView& v = view.games;
    // Another list, chip, sort or search: the focus stays on its game
    if (!(model.games == games_seen) || v.chip != games_view_seen.chip ||
        v.sort != games_view_seen.sort) {
        Menu::GamesChanged(model.games, v);
        if (v.chip != games_view_seen.chip || v.sort != games_view_seen.sort ||
            model.games.search != games_seen.search) {
            view.scroll[static_cast<std::size_t>(Menu::Tab::Games)] = 0.0f;
        }
        games_seen = model.games;
        games_view_seen = v;
    }
    enabled = enabled && view.tab == Menu::Tab::Games &&
              model.notice.kind == Menu::ModsDialogKind::None;
    const bool x_edge = enabled && in.x && !games_x_down;
    games_x_down = in.x;
    const Focus::Dir dpad = !enabled        ? Focus::Dir::None
                            : in.dpad_up    ? Focus::Dir::Up
                            : in.dpad_down  ? Focus::Dir::Down
                            : in.dpad_left  ? Focus::Dir::Left
                            : in.dpad_right ? Focus::Dir::Right
                                            : Focus::Dir::None;
    const Focus::Dir dir = games_dir.Update(enabled, dpad, in.hand[0].stick.x, in.hand[0].stick.y,
                                            in.time_ns);
    if (!enabled) {
        return false;
    }
    if (dir != Focus::Dir::None) {
        Menu::GamesMove(dir, model, view, layout);
        games_x = x;
        games_y = y;
        games_shown = on_panel;
        return false;
    }
    if (!v.focus.shown) {
        return false;
    }
    // The beam moved, or came onto the panel: it points again
    constexpr float kMoved = 16.0f; // dp, over a hand's trembling
    if (on_panel && (!games_shown || std::hypot(x - games_x, y - games_y) > kMoved)) {
        v.focus.shown = false;
        return false;
    }
    if (!on_panel) {
        games_shown = false;
    }
    if (x_edge && model.games.list == layout.games && view.open_menu == Id::None) { // Options
        if (const Target t = Menu::GamesFocused(model, view); t.id == Id::GameTile) {
            Click({Id::GameOptions, t.index}, host, events);
        }
        return a_edge;
    }
    if (!a_edge || model.games.list != layout.games) {
        return a_edge;
    }
    const Target t = Menu::GamesFocused(model, view);
    if (t.id != Id::None) {
        Click(t, host, events);
    }
    return true;
}

// MenuPanel::Frame's tooltip: a beam resting on a setting.
void Panel::Tooltip(Target hover, float dt) {
    const Target rests = view.tab == Menu::Tab::Games && view.games.focus.shown
                             ? Menu::GamesFocused(model, view) // its focus rests too
                             : hover;
    const Id rest = rests.id;
    const bool indexed = rest == Id::GameTile || rest == Id::GameOptions ||
                         rest == Id::HostItem || rest == Id::UseGlobal || rest == Id::Scope || Menu::HasOptionTips(rest);
    const int rest_idx = indexed ? rests.index : -1;
    if (rest != rest_id || rest_idx != rest_index) {
        rest_id = rest;
        rest_index = rest_idx;
        rest_s = 0.0f;
        view.tooltip = Id::None;
        view.tooltip_index = -1;
    } else if (rest != Id::None && view.pressed.id == Id::None) {
        rest_s += dt;
        bool row_text = false;
        if (rest == Id::GameTile || rest == Id::GameOptions || rest == Id::UseGlobal) {
            row_text = true;
        } else if (rest == Id::HostItem) { // the Online tab's
            row_text = model.host_page && !model.host_page->Tip(rest_idx).empty();
        } else if (rest == Id::Scope) {
            row_text = rest_idx == 1 && model.scope == 1 &&
                       model.locked[static_cast<std::size_t>(Id::Scope)] == Menu::Lock::None;
        } else if (Menu::HasOptionTips(rest)) {
            row_text = rest_idx >= 0 ? !Menu::ExplainOption(rest, rest_idx).empty()
                                     : !Menu::ExplainFor(rest).empty();
        }
        const bool has_text =
            row_text || (!indexed && !Menu::ExplainFor(rest, model.core).empty()) ||
            model.locked[static_cast<std::size_t>(rest)] != Menu::Lock::None;
        if (rest_s >= kTooltipRest && has_text) {
            if (view.tooltip != rest || view.tooltip_index != rest_idx) {
                LogTooltip(rest, rest_idx);
            }
            view.tooltip = rest;
            view.tooltip_index = rest_idx;
        }
    }
    if (view.pressed.id != Id::None) {
        view.tooltip = Id::None;
        view.tooltip_index = -1;
    }
}

float& Panel::ListScroll() {
    return Menu::OnRowsPage(view) && !ZipShown(model, view)
               ? view.page_scroll[static_cast<std::size_t>(view.page)]
               : view.scroll[static_cast<std::size_t>(view.tab)];
}

// MenuPanel::Frame.
std::vector<Event> Panel::Frame(const HostState& host, const Fx::InputFrame& in, bool have_input,
                                int64_t now_ns, Output* out, const Input::MenuPad& gamepad) {
    std::vector<Event> events;
    if (!open) {
        return events;
    }
    const float dt =
        last_ns ? std::min(0.1f, static_cast<float>(now_ns - last_ns) * 1e-9f) : 0.0f;
    last_ns = now_ns;
    SetHasWindow(host.can_window); // PSXR next-files: Add Folder, Use My Own Image
    BuildModel(store, host, scope, &model);
    model.games.search = GamesSearchText(); // PSXR next-files: the keyboard's answer
    FillMods(model, view, now_ns / 1000000); // the mods service's Mods tab (menu_mods.cpp)
    online.Fill(model, view.tab == Menu::Tab::Host);
    if (std::exchange(online_on, online.Showing()) != online.Showing()) {
        view.scroll[static_cast<std::size_t>(Menu::Tab::Host)] = 0.0f;
    }
    if (view.tab == Menu::Tab::Controls) { // the bindings read only where the picture shows
        pad = Controls::GetPadPicture(store, host.profile, host.console, host.game);
    }
    if (!Menu::TabShown(view.tab, model)) { // a tab that went (the game ended): the first one
        const auto tabs = Menu::RailTabs(model);
        view.tab = tabs.empty() ? Menu::Tab::Settings : tabs.front();
        view.page = Menu::Page::Tabs;
    }
    if (Menu::OnRowsPage(view) && Menu::DrawnRowIds(model, view.page).empty()) {
        view.page = Menu::Page::Tabs; // the page's rows went (the game ended)
    }
    const bool browser = ZipShown(model, view);
    if (browser_shown && !browser && before_browser) {
        view.scroll[static_cast<std::size_t>(Menu::Tab::Settings)] = *before_browser;
        before_browser.reset();
    }
    browser_shown = browser;

    // ---- The beams ----
    const Fx::PanelQuad quad{pose, width_m, Height(), true};
    std::array<Fx::QuadHit, 2> hit{};
    std::array<bool, 2> edge{};
    for (int h = 0; h < 2; h++) {
        const auto& hand = in.hand[static_cast<std::size_t>(h)];
        const bool down = have_input && hand.trigger > (trigger_down[h] ? kLetGo : kPress);
        edge[h] = down && !trigger_down[h];
        trigger_down[h] = down;
        if (have_input && hand.active) {
            hit[h] = Fx::IntersectQuad(Fx::RayFromPose(hand.aim), quad);
        }
        if (edge[h] && hit[h].in_bounds) {
            active_hand = h;
        }
        if (hit[h].in_bounds) {
            out->ends[static_cast<std::size_t>(h)] = hit[h].point_world;
        }
    }
    out->active_hand = active_hand;
    int p = -1;
    if (press_hand >= 0) {
        p = press_hand;
    } else if (hit[active_hand].in_bounds) {
        p = active_hand;
    } else if (hit[1 - active_hand].in_bounds) {
        p = 1 - active_hand;
    }
    Target hover{};
    float x = 0.0f, y = 0.0f;
    if (p >= 0 && hit[p].on_plane) {
        x = hit[p].u * Menu::kPanelW;
        y = hit[p].v * Menu::kPanelH;
        if (hit[p].in_bounds) {
            hover = layout.HitTest(x, y);
        }
    }
    // A (right controller) clicks too, for the hand that points.
    const bool a = have_input && in.a;
    bool a_edge = a && !a_down;
    a_down = a;
    const bool b = have_input && in.b;
    bool b_edge = b && !b_down;
    b_down = b;
    // PSXR next-controls: a chip that listens has the controllers' presses (Azahar's EditInput;
    // A is then a button to give, and so are B and the triggers here): none works the menu.
    if (edit_controls.Listening()) {
        edit_controls.Frame(store, host, in, have_input, dt, hover == Target{Id::RemapCancel});
        a_edge = b_edge = false;
        edge = {};
        pad_was = kAllHeld; // the gamepads' are not the menu's either
    }

    // ---- The gamepads ----
    const auto rose = [&](bool Input::MenuPad::*button) {
        return have_input && gamepad.*button && !(pad_was.*button);
    };
    const bool pad_a = rose(&Input::MenuPad::accept);
    b_edge = b_edge || rose(&Input::MenuPad::back);
    const int pad_tab = rose(&Input::MenuPad::next_tab) ? 1 : rose(&Input::MenuPad::prev_tab) ? -1 : 0;
    const bool pad_used = pad_a || pad_tab != 0 || gamepad.up || gamepad.down || gamepad.left ||
                          gamepad.right || std::fabs(gamepad.stick[0][0]) > 0.4f ||
                          std::fabs(gamepad.stick[0][1]) > 0.4f;
    pad_was = gamepad;
    if (edge[0] || edge[1] || a_edge) {
        pad_shown = false; // the beam's again
    }
    if (pad_used) {
        pad_used_ns = now_ns;
        pad_beam_x = x;
        pad_beam_y = y;
    } else if (pad_shown && hit[active_hand].in_bounds && now_ns - pad_used_ns > 1'000'000'000 &&
               std::hypot(x - pad_beam_x, y - pad_beam_y) > 32.0f) {
        pad_shown = false;
    }
    const Menu::Tab tab_was = view.tab;
    const bool pad_free = have_input && press_hand < 0 && !edit_controls.Listening();
    Fx::InputFrame games_in = in;
    if (PadOnGames()) { // the Games tab's focus has them, as the D-pad and the left stick
        games_in.dpad_up |= gamepad.up;
        games_in.dpad_down |= gamepad.down || (pad_a && !view.games.focus.shown);
        games_in.dpad_left |= gamepad.left;
        games_in.dpad_right |= gamepad.right;
        games_in.x |= gamepad.options;
        if (std::hypot(gamepad.stick[0][0], gamepad.stick[0][1]) >
            std::hypot(in.hand[0].stick.x, in.hand[0].stick.y)) {
            games_in.hand[0].stick = {gamepad.stick[0][0], gamepad.stick[0][1]};
        }
    }
    PadFrame(gamepad, pad_free && !PadOnGames(), pad_a, host, now_ns, &events);
    LogPadFocus();

    // ---- The Games tab's focus ----
    if (GamesInput(games_in, have_input && press_hand < 0, p >= 0 && hit[p].in_bounds, x, y,
                   a_edge || (pad_a && tab_was == Menu::Tab::Games), host, &events)) {
        a_edge = false;
    }
    if (pad_free && pad_tab != 0 && view.open_menu == Id::None && !edit_controls.Editing() &&
        model.notice.kind == Menu::ModsDialogKind::None) {
        PadTab(pad_tab, host, &events);
    }
    if (pad_used && view.tab != tab_was) { // the focus stays on the tab
        const auto tabs = Menu::RailTabs(model);
        pad_shown = true;
        pad_again = Menu::Focus::Dir::None;
        pad_at.t = {Id::TabButton, static_cast<int>(view.tab)};
        if (view.tab == Menu::Tab::Games) {
            view.games.focus.shown = true;
            view.games.focus.area = Menu::Focus::Area::Rail;
            view.games.focus.rail =
                static_cast<int>(std::find(tabs.begin(), tabs.end(), view.tab) - tabs.begin());
        }
    }
    const bool pad_focus = pad_shown && !PadOnGames() && pad_at.t.id != Id::None;
    if (view.games.focus.shown && view.tab == Menu::Tab::Games) {
        hover = {}; // one or the other
    }

    // ---- Press, drag, release ----
    // The list of the tab shown; another tab (or a click that moved it) stops a fling and a
    // stick's build-up.
    const auto list_scroll = [this]() -> float& { return ListScroll(); };
    if (view.tab != scroll_tab || view.page != scroll_page || list_scroll() != scroll_seen) {
        scroll_tab = view.tab;
        scroll_page = view.page;
        list_drag.Stop();
        stick_scroll.Reset();
    }
    const bool can_scroll =
        layout.max_scroll > 0.0f && !layout.scroll_locked && view.open_menu == Id::None;
    const bool press_edge = press_hand < 0 && p >= 0 && (edge[p] || a_edge);
    if (press_edge) {
        list_drag.Stop(); // a press catches a coasting list
    }
    // A press in the list's empty space can drag it too
    const bool on_list = press_edge && can_scroll && layout.bar.Valid() && hit[p].in_bounds &&
                         layout.bar.list.Contains(x, y);
    if (press_edge && hover.id == Id::Scrollbar && can_scroll && layout.bar.Valid()) {
        // The thumb held (it follows the beam), or the track paged
        press_hand = p;
        view.pressed = hover;
        list_scroll() = bar_press.Begin(layout.bar, list_scroll(), y);
    } else if (press_edge && ((hover.id != Id::None && hover.id != Id::Scrollbar) || on_list)) {
        press_hand = p;
        view.pressed = hover;
        press_s = 0.0f;
        list_drag.Press(y, list_scroll(), press_s); // a press that moves scrolls the list
        if (Menu::SliderFor(hover.id).max > 1.0f && hover.index != Menu::kLabelIndex &&
            view.open_menu == Id::None) {
            view.dragging = hover.id;
        }
    }
    if (press_hand >= 0) {
        press_s += dt;
        if (bar_press.Active()) {
            if (p == press_hand && hit[p].on_plane && layout.bar.Valid()) {
                list_scroll() = bar_press.Update(layout.bar, list_scroll(), y, dt);
            }
        } else if (view.dragging != Id::None) {
            const float t = layout.SliderAt(view.dragging, x);
            if (t >= 0.0f) {
                view.drag_t = t;
            }
        } else if (can_scroll && p == press_hand && hit[p].on_plane) {
            // Dragged past the slop: the list follows the beam and nothing is clicked.
            float s = list_scroll();
            if (list_drag.Move(y, press_s, s, layout.max_scroll)) {
                list_scroll() = s;
                view.pressed = {};
            }
        }
        const bool let_go = !trigger_down[press_hand] && !a_down; // both let go
        if (let_go) {
            if (bar_press.Active()) {
                bar_press.End();
            } else if (list_drag.Dragging()) {
                // Let go while moving, it coasts on (no snapping to a row).
            } else if (view.dragging != Id::None) {
                const Menu::SliderRange r = Menu::SliderFor(view.dragging);
                const float value =
                    r.min + std::round(view.drag_t * (r.max - r.min) / r.step) * r.step;
                SetSetting(store, host, scope, view.dragging, static_cast<int>(value), &events);
                view.dragging = Id::None;
            } else if (view.pressed.id != Id::None && hover == view.pressed) {
                Click(hover, host, &events);
            } else if (view.open_menu != Id::None && hover.id == Id::None) {
                view.open_menu = Id::None; // pressed off the menu
            }
            list_drag.Release(press_s);
            view.pressed = {};
            press_hand = -1;
        }
    } else if (p < 0 && (edge[0] || edge[1] || a_edge) && view.open_menu != Id::None) {
        view.open_menu = Id::None; // a click beside the panel closes a drop-down menu
    }
    if (bar_press.Active()) {
        hover = {Id::Scrollbar}; // held, it stays wide wherever the beam is
    } else if (list_drag.Dragging()) {
        hover = {}; // no row lights up under a dragging beam
    }
    if (pad_focus) {
        hover = pad_at.t;
    }
    view.hover = hover;

    // ---- B: back ----
    if (b_edge && edit_controls.Editing()) {
        edit_controls.Back(); // Azahar: B stops listening (here a chip has B then), then leaves
    } else if (b_edge) {
        if (view.open_menu != Id::None) {
            view.open_menu = Id::None;
        } else if (model.notice.kind != Menu::ModsDialogKind::None) {
            Click({Id::DialogCancel}, host, &events); // PSXR covers: the question's Not Now
        } else if (const Target mb = ModsBack(model, view); mb.id != Id::None) {
            Click(mb, host, &events); // the Mods tab's dialog, then its page (menu_mods.cpp)
        } else if (view.page != Menu::Page::Tabs) {
            view.page = Menu::Page::Tabs;
        } else if (view.tab == Menu::Tab::Host && online.GoBack()) {
            // from the server's games to the tab's first page
        } else if (view.tab == Menu::Tab::Games && !model.games.search.empty() &&
                   model.notice.kind == Menu::ModsDialogKind::None) { // Azahar's
            SetGamesSearch({});
        } else {
            VR_LOG_INFO("menu: B continues the game");
            Click({Id::Continue}, host, &events);
        }
    }

    // ---- Sticks: scroll the list (list_scroll.h) ----
    float sy = 0.0f;
    if (have_input) {
        for (const auto& hand : in.hand) {
            if (view.tab == Menu::Tab::Games && &hand == &in.hand[0]) {
                continue; // the left one moves its focus
            }
            if (std::fabs(hand.stick.y) > std::fabs(sy)) {
                sy = hand.stick.y;
            }
        }
        if (std::fabs(gamepad.stick[1][1]) > std::fabs(sy)) {
            sy = gamepad.stick[1][1];
        }
    }
    {
        // Either stick; the further it is pushed the faster, and held over it speeds up. A
        // held thumb or a dragged list has the scroll to itself; let go, the stick stops it.
        float& s = list_scroll();
        // (a page just opened or left isn't drawn yet: its list's end isn't known)
        const bool drawn = layout_page == view.page && layout_browser == ZipShown(model, view);
        const bool can = drawn && layout.max_scroll > 0.0f && !layout.scroll_locked &&
                         view.open_menu == Id::None && !bar_press.Active() &&
                         !list_drag.Dragging();
        if (can) {
            const float view_h = layout.bar.Valid() ? layout.bar.list.H() : Menu::kPanelH * 0.6f;
            s = stick_scroll.Update(sy, dt, s, layout.max_scroll, view_h, layout.scroll_step);
            if (stick_scroll.Active()) {
                list_drag.Stop();
            }
            s = list_drag.Coast(s, layout.max_scroll, dt);
        } else {
            stick_scroll.Reset();
            if (layout.scroll_locked || view.open_menu != Id::None) {
                list_drag.Stop();
            }
        }
        if (drawn) {
            s = std::clamp(s, 0.0f, layout.max_scroll);
        }
        if (view.tab == Menu::Tab::Games && can && !stick_scroll.Active() &&
            !list_drag.Flinging() && press_hand < 0) { // rests on a row's edge
            const float rest_at = Menu::GamesRestScroll(s, layout.max_scroll);
            s += (rest_at - s) * std::min(1.0f, dt * 14.0f);
            if (std::fabs(rest_at - s) < 0.5f) {
                s = rest_at;
            }
        }
        scroll_seen = s;
    }

    edit_controls.Fill(store, host, model, view); // Edit Controls' chips and MenuView::remap
    Tooltip(hover, dt);
    GamesTitleScroll(dt);

    // ---- A redraw when anything changed; the newest drawing ----
    const std::optional<Target> ring = pad_focus ? std::optional<Target>{pad_at.t} : std::nullopt;
    if (!posted_any || !(model == posted_model) || !(view == posted_view) ||
        !(pad == posted_pad) || ring != posted_ring) {
        posted_any = true;
        posted_model = model;
        posted_view = view;
        posted_pad = pad;
        posted_ring = ring;
        {
            std::scoped_lock lock{shared->mutex};
            shared->job = true;
            shared->job_seq = ++posted;
            shared->job_model = model;
            shared->job_view = view;
            shared->job_pad = pad;
            shared->job_ring = ring;
        }
        shared->cv.notify_one();
    }
    {
        std::scoped_lock lock{shared->mutex};
        if (shared->done_seq != uploaded && !shared->pixels.empty()) {
            uploaded = shared->done_seq;
            front.swap(shared->pixels);
            layout = shared->layout;
            layout_page = shared->layout_page;
            layout_browser = shared->layout_browser;
            out->pixels = front.data();
        }
    }
    out->shown = uploaded >= open_seq;
    // Only a drawing of the newest model and view: an older one (the section before a click)
    // would be logged under the new page (gate p3 lost PS1's Internal Resolution that way).
    if (out->pixels && out->shown && uploaded == posted) {
        LogPlaces();
    }
    return events;
}

// PSXR_MENU_PLACES=1 (test aid): the tooltip as TabMenu words it (a lock's reason before the
// row's own words), when it shows.
void Panel::LogTooltip(Id id, int index) const {
    static const bool wanted = std::getenv("PSXR_MENU_PLACES") != nullptr;
    if (!wanted) {
        return;
    }
    const Menu::Lock lock = model.locked[static_cast<std::size_t>(id)];
    const std::string text = id == Id::HostItem && model.host_page ? model.host_page->Tip(index)
                             : lock != Menu::Lock::None ? Menu::ExplainLock(lock)
                             : index >= 0 && Menu::HasOptionTips(id)
                                 ? (Menu::HostExplainOption(id, index, model.core).empty()
                                        ? Menu::ExplainOption(id, index)
                                        : Menu::HostExplainOption(id, index, model.core))
                                 : Menu::ExplainFor(id, model.core);
    VR_LOG_INFO("menu: tooltip %s (%d, lock %d): %s", Menu::LabelFor(id).c_str(), index,
                static_cast<int>(lock), text.c_str());
}

// PSXR_MENU_PLACES=1 (test aid): where a gamepad's focus went, by LogPlaces' numbers.
void Panel::LogPadFocus() {
    static const bool wanted = std::getenv("PSXR_MENU_PLACES") != nullptr;
    if (wanted && pad_shown && !(pad_at.t == pad_logged)) {
        pad_logged = pad_at.t;
        VR_LOG_INFO("menu: gamepad focus %d,%d", static_cast<int>(pad_logged.id), pad_logged.index);
    }
}

// PSXR_MENU_PLACES=1 (test aid): every target's place on the panel (dp from its top left) as
// drawn, once each time the page changes, for scripted beams in mock runs.
void Panel::LogPlaces() {
    static const bool wanted = std::getenv("PSXR_MENU_PLACES") != nullptr;
    if (!wanted) {
        return;
    }
    char page[256]; // PSXR next-files: and Install from Zip's folder
    std::snprintf(page, sizeof page, "%d/%d/%d/%d/%.0f", static_cast<int>(view.tab),
                  static_cast<int>(view.section), static_cast<int>(view.page),
                  static_cast<int>(view.open_menu), ListScroll());
    // Every row of the table once (gates.py fails one that no console ever ran unlocked), then the
    // rows that show now and their locks (0: none; 128 and up: PSXR's own), each time that
    // changes: gates.py runs every one of them.
    if (!table_logged) {
        table_logged = true;
        std::string all;
        for (const RowEntry& r : Rows()) {
            // The Console section's button by the name it has where it shows (PS2's Analog).
            all += (all.empty() ? "" : "|") +
                   (r.id == Id::HostConsoleButton ? std::string{kAnalogButton} : Menu::LabelFor(r.id));
        }
        VR_LOG_INFO("menu: table rows: %s", all.c_str());
    }
    std::string shown;
    for (const RowEntry& r : Rows()) {
        if (RowShown(model.core, r.id)) {
            shown += (shown.empty() ? "" : "|") + Menu::LabelFor(r.id) + "=" +
                     std::to_string(static_cast<int>(model.locked[static_cast<std::size_t>(r.id)]));
        }
    }
    if (shown != rows_logged) {
        rows_logged = shown;
        VR_LOG_INFO("menu: rows shown: %s", shown.c_str());
    }
    if (view.tab == Menu::Tab::Mods) { // its segment, page and what is on it (menu_mods.cpp)
        const std::size_t n = std::strlen(page);
        std::snprintf(page + n, sizeof page - n, "/m%d.%d.%d.%zu", static_cast<int>(view.mods_segment),
                      static_cast<int>(view.mods_page), static_cast<int>(view.textures_page),
                      layout.hits.size());
    }
    if (view.tab == Menu::Tab::Host) { // PSXR online: the page and its games
        const std::size_t n = std::strlen(page);
        std::snprintf(page + n, sizeof page - n, "%s", online.PageKey().c_str());
    }
    if (view.tab == Menu::Tab::Controls) { // Edit Controls: editing, the chip listening
        const std::size_t n = std::strlen(page);
        std::snprintf(page + n, sizeof page - n, "%s", edit_controls.PageKey().c_str());
    }
    if (model.notice.kind != Menu::ModsDialogKind::None) { // PSXR next-files: a notice over it
        const std::size_t n = std::strlen(page);
        std::snprintf(page + n, sizeof page - n, "/n%d", static_cast<int>(model.notice.kind));
    }
    if (const auto& zip = model.mods.zip; zip.open) { // PSXR next-files: Install from Zip's page
        const std::size_t n = std::strlen(page);
        std::snprintf(page + n, sizeof page - n, "/z%s.%zu.%d%s", zip.folder_text.c_str(),
                      zip.entries.size(), static_cast<int>(zip.dialog.kind), zip.working ? ".w" : "");
    }
    // PSXR next-files: and again when the page's hits change (a row that shows under a choice, as
    // Import Lossless.dll under Frame Generation)
    const std::string logged_key = std::string(page) + "#" + std::to_string(layout.hits.size());
    if (places_logged == logged_key) {
        return;
    }
    places_logged = logged_key;
    for (const Menu::MenuLayout::Hit& h : layout.hits) {
        // Its name: the tab's, the row's label, and a choice's word ("3D Conversion: Off").
        std::string name = h.t.id == Id::TabButton ? kTabNames[std::clamp(h.t.index, 0, static_cast<int>(std::size(kTabNames)) - 1)]
                                                   : Menu::LabelFor(h.t.id);
        if (const std::string own = edit_controls.PlaceName(h.t, model); !own.empty()) {
            name = own; // "Chip Cross", "Device Frame Controllers"
        } else if (h.t.id == Id::HostItem) {
            name = online.PlaceName(h.t.index);
        } else if (model.notice.kind != Menu::ModsDialogKind::None &&
                   (h.t.id == Id::DialogConfirm || h.t.id == Id::DialogCancel ||
                    h.t.id == Id::DialogExtra)) {
            name = h.t.id == Id::DialogConfirm  ? model.notice.confirm
                   : h.t.id == Id::DialogCancel ? model.notice.cancel
                                                : model.notice.extra;
        } else if (h.t.id == Id::Slot) {
            name = "Slot " + std::to_string(h.t.index);
        } else if (h.t.id == Id::ZipEntry && h.t.index >= 0 && // PSXR next-files: by their names
                   h.t.index < static_cast<int>(model.mods.zip.entries.size())) {
            name = model.mods.zip.entries[static_cast<std::size_t>(h.t.index)].name;
        } else if (h.t.id == Id::ZipChip && h.t.index >= 0 &&
                   h.t.index < static_cast<int>(model.mods.zip.chips.size())) {
            name = model.mods.zip.chips[static_cast<std::size_t>(h.t.index)].label;
        } else if (h.t.id == Id::Cheat && h.t.index >= 0 &&
                   h.t.index < static_cast<int>(model.mods.cheats.cheats.size())) {
            name = model.mods.cheats.cheats[static_cast<std::size_t>(h.t.index)].name;
        } else if (h.t.id == Id::TexturePack && h.t.index >= 0 &&
                   h.t.index < static_cast<int>(model.mods.textures.packs.size())) {
            name = model.mods.textures.packs[static_cast<std::size_t>(h.t.index)].name;
        } else if ((h.t.id == Id::TextureLayer || h.t.id == Id::LayerUp || h.t.id == Id::LayerDown) &&
                   h.t.index >= 0 && h.t.index < static_cast<int>(model.mods.textures.layers.size())) {
            const auto& row = model.mods.textures.layers[static_cast<std::size_t>(h.t.index)];
            name = std::string(h.t.id == Id::LayerUp     ? "Move Up: "
                               : h.t.id == Id::LayerDown ? "Move Down: "
                                                         : "Enabled Textures: ") +
                   row.name;
        } else if (h.t.id == Id::GameTile && layout.games && h.t.index >= 0 &&
                   h.t.index < static_cast<int>(layout.games->games.size())) {
            name = "Game: " + layout.games->games[static_cast<std::size_t>(h.t.index)].title;
        } else if (h.t.id != Id::TabButton && h.t.index >= 0) {
            // The choices as drawn for the console (menu_rows.cpp's host rules).
            const std::vector<std::string> own =
                h.t.id == Id::ImmersiveMode        ? Menu::HostImmersiveChoices(model.core)
                : h.t.id == Id::ScreenShape        ? Menu::HostScreenShapes(model.core)
                : h.t.id == Id::DepthEdges         ? Menu::HostEdgeFills(model.core)
                : h.t.id == Id::Shader             ? Menu::ShaderOptions(model.core)
                : h.t.id == Id::InternalResolution ? Menu::ResolutionOptions(model.core)
                : h.t.id == Id::RefreshRate        ? Menu::RefreshRateOptions(model.refresh_rates)
                : h.t.id == Id::Background         ? Menu::BackgroundOptions(model.passthrough_ok)
                                                   : std::vector<std::string>{};
            const std::vector<std::string>& options = own.empty() ? Menu::OptionsFor(h.t.id) : own;
            if (h.t.index < static_cast<int>(options.size())) {
                name += (name.empty() ? "" : ": ") + options[static_cast<std::size_t>(h.t.index)];
            }
        }
        VR_LOG_INFO("menu: places %s: %d,%d \"%s\" at %.0f,%.0f (%.0f-%.0f, %.0f-%.0f)", page,
                    static_cast<int>(h.t.id), h.t.index, name.c_str(), h.r.Cx(),
                    (h.r.y0 + h.r.y1) * 0.5f, h.r.x0, h.r.x1, h.r.y0, h.r.y1);
    }
    for (const Menu::MenuLayout::SliderTrack& s : layout.sliders) {
        VR_LOG_INFO("menu: places %s: slider %d \"%s\" track %.0f-%.0f", page,
                    static_cast<int>(s.id), Menu::LabelFor(s.id).c_str(), s.x0, s.x1);
    }
}

std::vector<Event> Panel::ClickForTest(const HostState& host, Target t) {
    std::vector<Event> events;
    BuildModel(store, host, scope, &model);
    FillMods(model, view, 0);
    Click(t, host, &events);
    BuildModel(store, host, scope, &model);
    FillMods(model, view, 0);
    return events;
}

std::vector<uint32_t> Panel::DrawNow(Menu::MenuLayout* layout_out) const {
    Menu::Kit kit(px_per_dp);
    Menu::TabMenu menu;
    frame_xr::ui::Canvas canvas;
    SetPadDiagram(menu, canvas, pad);
    SetEditPadArt(menu, canvas, pad); // Edit Controls' drawing (menu_edit.cpp)
    canvas.Init(tex_w, tex_h);
    kit.Begin(canvas);
    menu.Draw(kit, model, view);
    DrawPadRing(kit, menu.Layout(), posted_ring);
    if (layout_out) {
        *layout_out = menu.Layout();
    }
    return std::move(canvas.px);
}

// MenuPanel::Worker: draws what Frame posted, on its own thread (a drawing takes a few ms).
void Panel::Worker() {
    Menu::Kit kit(px_per_dp);
    Menu::TabMenu menu;
    frame_xr::ui::Canvas canvas;
    Controls::PadPicture p;
    SetPadDiagram(menu, canvas, p);
    SetEditPadArt(menu, canvas, p);
    bool logged = false;
    while (true) {
        Menu::MenuModel m;
        Menu::MenuView v;
        std::optional<Target> ring;
        uint64_t seq;
        {
            std::unique_lock lock{shared->mutex};
            shared->cv.wait(lock, [this] { return shared->quit || shared->job; });
            if (shared->quit) {
                return;
            }
            shared->job = false;
            seq = shared->job_seq;
            m = shared->job_model;
            v = shared->job_view;
            p = shared->job_pad;
            ring = shared->job_ring;
        }
        const auto t0 = std::chrono::steady_clock::now();
        canvas.Init(tex_w, tex_h);
        kit.Begin(canvas);
        menu.Draw(kit, m, v);
        DrawPadRing(kit, menu.Layout(), ring);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
        {
            std::scoped_lock lock{shared->mutex};
            shared->pixels.swap(canvas.px);
            shared->layout = menu.Layout();
            shared->layout_page = v.page;
            shared->layout_browser = ZipShown(m, v);
            shared->done_seq = seq;
        }
        if (!logged) {
            logged = true;
            VR_LOG_INFO("menu: first drawing in %lld ms", static_cast<long long>(ms));
        }
    }
}

} // namespace PSXR::VR::SharedMenu
