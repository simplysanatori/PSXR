// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Azahar VR's shared menu as PSXR shows it: for a PS1, PS2 and PSP game (and none), every tab,
// section and page drawn by TabMenu itself, every text it draws and every tooltip of what can be
// pointed at; no 3DS, DS, GBA, Game Boy, Homebrew, Kid Icarus, PokeDaisy or Azahar word, and no
// row without a setting or action behind it (menu_rows.h). Then what a click on each row writes,
// through MenuPanel's own Click (the beam's release), and only that key.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <regex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "frame_xr/menu/core_rows.h"
#include "frame_xr/menu/md3.h"
#include "frame_xr/menu/swkbd_model.h"
#include "frame_xr/menu/tab_menu.h"
#include "vr/menu/menu_settings.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"
#include "vr/controls/controls_page.h"
#include "vr/input/gamepad_store.h"
#include "vr/mods/mods_bus.h"
#include "vr/achievements/achievements.h"
#include "vr/online/key_files.h"
#include "vr/online/romm_session.h"
#include "vr/shared_menu/menu_host.h"
#include "vr/shared_menu/menu_online.h"
#include "vr/shared_menu/menu_pad.h"
#include "vr/shared_menu/menu_panel.h"
#include "vr/shared_menu/menu_rows.h"

using namespace PSXR::VR;
namespace Menu = FrameXr::Menu;
namespace SM = PSXR::VR::SharedMenu;
using Menu::Id;

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        ++g_checks;                                                                                \
        if (!(cond)) {                                                                             \
            ++g_failed;                                                                            \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                   \
        }                                                                                          \
    } while (0)

namespace {

const std::regex kBanned(
    R"((^|[^A-Za-z0-9])(3DS|DS|DSi|GBA|GB|GBC|Game Boy|Homebrew|Kid Icarus|Icarus|PokeDaisy|Azahar|Citra|Nintendo|Ocarina|CTGP)([^A-Za-z0-9]|$))");

// What can be pointed at without a setting or action behind it: moving about the menu.
bool Navigation(Id id) {
    switch (id) {
    case Id::None:
    case Id::TabButton:
    case Id::SettingsSection:
    case Id::Scope:
    case Id::ScopeMore:
    case Id::UseGlobal:
    case Id::Scrollbar:
    case Id::Continue:
    case Id::SlotsBack:
    case Id::Slot:
    case Id::More3dSettings: // the Graphics section's pages
    case Id::PictureSettings:
    case Id::PerformanceSettings:
    case Id::GameTile:
    case Id::GameChip:
    case Id::GamesSort:
    // PSXR covers: a tile's Options and Download Thumbnails go to the covers feed (menu_panel.cpp
    // GamesAction, GamesDownload; cover_feed.h)
    case Id::GameOptions:
    case Id::DownloadThumbnails:
    // PSXR next-files: Search opens the game keyboard, Add Folder Qt's dialog in PSXR's Window
    // (menu_panel.cpp GamesClick)
    case Id::GamesSearch:
    case Id::GamesSearchChip:
    case Id::GamesSearchClear:
    case Id::GamesAddFolder:
    // PSXR next-controls: Edit Controls and its page work the bindings (menu_edit.cpp)
    case Id::EditControls:
    case Id::RemapChip:
    case Id::RemapCancel:
    case Id::RemapReset:
    case Id::RemapDone:
    case Id::ShareButtons:
    case Id::EditDevice:
    // PSXR next-controls: Load State's Autosave card (Panel::Click, vr_shell.cpp LoadAutosave)
    case Id::SavesHeader:
    case Id::AutosaveCard:
    case Id::AutosaveEntry:
    case Id::AutosaveSettings:
    case Id::UndoLoad:
    // PSXR online: the Online tab's items (menu_online.cpp Click)
    case Id::HostItem:
        return true;
    default:
        return false;
    }
}

Menu::GamesList SomeGames() {
    std::vector<Menu::GameEntry> rows(3);
    rows[0].path = "/games/a.cue";
    rows[0].title = "Game One";
    rows[0].file_name = "Game One (USA)";
    rows[0].system = Common::GameSystem::PS1;
    rows[1].path = "/games/b.iso";
    rows[1].title = "Game Two";
    rows[1].file_name = "Game Two (USA)";
    rows[1].system = Common::GameSystem::PS2;
    rows[2].path = "/games/c.cso";
    rows[2].title = "Game Three";
    rows[2].file_name = "Game Three (USA)";
    rows[2].system = Common::GameSystem::PSP;
    return std::make_shared<const Menu::GamesSnapshot>(Menu::MakeSnapshot(std::move(rows), {}));
}

SM::HostState HostFor(UI::Console console, bool playing) {
    SM::HostState h;
    h.console = playing ? console : UI::Console::None;
    if (playing) {
        h.game = "GAME-00001";
        h.title = "Game Two";
        h.running = "/games/b.iso";
    }
    h.three_d.known = playing;
    h.three_d.has_3d = true;
    h.three_d.geometry = true;
    h.three_d.zbuffer = true;
    h.games = SomeGames();
    h.quick_save = playing;
    h.slots[2] = "2026-12-16 10:00";
    return h;
}

struct Seen {
    std::set<std::string> texts;
    std::set<Id> ids;
    int pages = 0;
    int tooltips = 0;
};

/// A gamepad's focus (menu_pad.h) comes from where it starts to everything a beam can click, and
/// back. The Games tab's grid has Azahar's own.
void PadReaches(const Menu::MenuLayout& layout, const Menu::MenuModel& m, const Menu::MenuView& v) {
    if (v.tab == Menu::Tab::Games && m.notice.kind == Menu::ModsDialogKind::None) {
        return;
    }
    using Menu::Focus::Dir;
    const auto hits = SM::PadTargets(layout, m, v);
    if (hits.empty()) {
        return;
    }
    const auto from = [&hits, &v](int start) {
        std::set<int> seen{start};
        std::vector<int> next{start};
        while (!next.empty()) {
            const int at = next.back();
            next.pop_back();
            for (const Dir dir : {Dir::Up, Dir::Down, Dir::Left, Dir::Right}) {
                const int to = SM::PadStep(hits, hits[static_cast<std::size_t>(at)], dir, static_cast<int>(v.tab));
                if (to >= 0 && seen.insert(to).second) {
                    next.push_back(to);
                }
            }
        }
        return seen;
    };
    const int start = SM::PadNearest(hits, Menu::kPanelW * 0.4f, Menu::kPanelH * 0.25f);
    const auto all = from(start);
    CHECK(all.size() == hits.size());
    for (int i = 0; i < static_cast<int>(hits.size()); i++) {
        const Menu::Target t = hits[static_cast<std::size_t>(i)].t;
        if (!all.count(i)) {
            std::printf("  a gamepad does not reach %d,%d \"%s\" (tab %d, page %d)\n", static_cast<int>(t.id),
                        t.index, Menu::LabelFor(t.id).c_str(), static_cast<int>(v.tab), static_cast<int>(v.page));
        }
    }
}

void Look(const Menu::MenuModel& m, Menu::MenuView v, Seen* seen,
          const Controls::PadPicture* pad = nullptr) {
    Menu::Kit kit(1.0f);
    frame_xr::ui::Canvas canvas;
    canvas.Init(static_cast<int>(Menu::kPanelW), static_cast<int>(Menu::kPanelH));
    Menu::TabMenu menu;
    if (pad) { // Edit Controls' drawing (menu_edit.cpp)
        SM::SetEditPadArt(menu, canvas, *pad);
    }
    // Down the list, a screen at a time, so every row is drawn.
    for (float scroll = 0.0f;; scroll += 200.0f) {
        v.scroll[static_cast<std::size_t>(v.tab)] = scroll;
        v.page_scroll[static_cast<std::size_t>(v.page)] = scroll;
        std::vector<Menu::DrawnText> drawn;
        kit.RecordText(&drawn);
        kit.Begin(canvas);
        menu.Draw(kit, m, v);
        kit.RecordText(nullptr);
        seen->pages++;
        for (const Menu::DrawnText& d : drawn) {
            seen->texts.insert(d.text);
        }
        const std::vector<Menu::MenuLayout::Hit> hits = menu.Layout().hits;
        PadReaches(menu.Layout(), m, v);
        for (const Menu::MenuLayout::Hit& h : hits) {
            seen->ids.insert(h.t.id);
            seen->texts.insert(Menu::LabelFor(h.t.id));
            seen->texts.insert(Menu::ExplainFor(h.t.id, m.core));
            // The choices as the menu has them for the host's console (Immersive Mode's own).
            const std::vector<std::string> own =
                h.t.id == Id::ImmersiveMode ? Menu::HostImmersiveChoices(m.core)
                : h.t.id == Id::ScreenShape ? Menu::HostScreenShapes(m.core)
                                            : std::vector<std::string>{};
            for (const std::string& o : own.empty() ? Menu::OptionsFor(h.t.id) : own) {
                seen->texts.insert(o);
            }
            // The tooltip the beam resting on it shows (a choice's, a lock's, the Per-Game
            // count, a game tile's lines), as drawn.
            Menu::MenuView tip = v;
            tip.hover = h.t;
            tip.tooltip = h.t.id;
            tip.tooltip_index = h.t.index;
            std::vector<Menu::DrawnText> tip_drawn;
            kit.RecordText(&tip_drawn);
            kit.Begin(canvas);
            Menu::TabMenu tip_menu;
            if (pad) {
                SM::SetEditPadArt(tip_menu, canvas, *pad);
            }
            tip_menu.Draw(kit, m, tip);
            kit.RecordText(nullptr);
            seen->tooltips++;
            for (const Menu::DrawnText& d : tip_drawn) {
                seen->texts.insert(d.text);
            }
        }
        if (scroll >= menu.Layout().max_scroll) {
            break;
        }
    }
}

constexpr std::array<Menu::Page, 3> kRowsPages{Menu::Page::More3d, Menu::Page::Picture,
                                               Menu::Page::Performance};

/// The rows of a Graphics page that TabMenu draws and the beam can find, over its whole list, in the
/// order they come; and how far the list scrolls.
std::vector<Id> RowsOnPanel(const Menu::MenuModel& m, Menu::Page page, float* max_scroll = nullptr) {
    Menu::Kit kit(1.0f);
    frame_xr::ui::Canvas canvas;
    canvas.Init(static_cast<int>(Menu::kPanelW), static_cast<int>(Menu::kPanelH));
    Menu::TabMenu menu;
    Menu::MenuView v;
    v.tab = Menu::Tab::Settings;
    v.section = Menu::SettingsSection::Graphics;
    v.page = page;
    std::vector<Id> out;
    for (float scroll = 0.0f;; scroll += 72.0f) {
        v.scroll[static_cast<std::size_t>(v.tab)] = page == Menu::Page::Tabs ? scroll : 0.0f;
        v.page_scroll[static_cast<std::size_t>(page)] = scroll;
        kit.Begin(canvas);
        menu.Draw(kit, m, v);
        for (const Menu::MenuLayout::Hit& h : menu.Layout().hits) {
            const bool on_list = h.r.y0 >= 100.0f && h.r.x0 >= 104.0f && h.t.id != Id::Scrollbar &&
                                 h.t.id != Id::ScopeMore && h.t.id != Id::Scope;
            if (on_list && std::find(out.begin(), out.end(), h.t.id) == out.end()) {
                out.push_back(h.t.id);
            }
        }
        if (max_scroll) {
            *max_scroll = menu.Layout().max_scroll;
        }
        if (scroll >= menu.Layout().max_scroll) {
            return out;
        }
    }
}

Seen LookEverywhere(const Menu::MenuModel& m) {
    Seen seen;
    for (const Menu::Tab tab : Menu::RailTabs(m)) {
        Menu::MenuView v;
        v.tab = tab;
        if (tab == Menu::Tab::Settings) {
            for (int s = 0; s < static_cast<int>(Menu::SettingsSection::Count); s++) {
                v.section = static_cast<Menu::SettingsSection>(s);
                if (Menu::SectionShown(v.section, m)) {
                    Look(m, v, &seen);
                }
                if (v.section == Menu::SettingsSection::Graphics) {
                    for (const Menu::Page p : kRowsPages) {
                        if (!Menu::DrawnRowIds(m, p).empty()) {
                            v.page = p;
                            Look(m, v, &seen);
                        }
                    }
                    v.page = Menu::Page::Tabs;
                }
            }
            v.section = Menu::SettingsSection::General;
            v.open_menu = Id::ScopeMore;
            Look(m, v, &seen);
        } else if (tab == Menu::Tab::Main) {
            for (const Menu::Page p : {Menu::Page::Tabs, Menu::Page::SaveSlots, Menu::Page::LoadSlots}) {
                v.page = p;
                Look(m, v, &seen);
            }
        } else if (tab == Menu::Tab::Games) {
            Look(m, v, &seen);
            v.open_menu = Id::GamesSort;
            Look(m, v, &seen);
        } else {
            Look(m, v, &seen);
        }
    }
    return seen;
}

const char* ConsoleName(UI::Console c) {
    return c == UI::Console::PS1 ? "PS1" : c == UI::Console::PSP ? "PSP" : "PS2";
}

/// Every key written while `f` runs.
template <typename F>
std::vector<std::string> Written(SettingsStore& store, F&& f) {
    std::vector<std::string> keys;
    const int sub = store.Subscribe(
        {}, [&keys](const std::string& key, const SettingValue&) { keys.push_back(key); });
    f();
    store.Unsubscribe(sub);
    return keys;
}

} // namespace

int main() {
    SM::InstallHostRules();

    // ---- Fast Forward Speed's tooltip names PSXR's chord (View + Right Trigger) ----
    CHECK(Menu::ExplainFor(Menu::Id::FastForwardSpeed, Menu::CoreCaps{}) ==
          "How fast View + Right Trigger runs the game.");

    // ---- PSXR next-controls: Edit Controls (menu_edit.cpp): a chip listens and takes the next
    // press, swapped; the game's own table in Per-Game, the global one in Global; Reset; Cancel;
    // B and the triggers can be given ----
    {
        namespace In = PSXR::VR::Input;
        using In::PadTarget;
        MemorySettingsStore store;
        UI::SetDefaults(store);
        const SM::HostState host = HostFor(UI::Console::PS2, true);
        const auto table = [&store, &host](bool own) {
            return In::ReadBindings(store, In::Profile::Frame, In::PadFamily::DualShock,
                                    own ? host.game : std::string());
        };
        const auto name = [](const In::StoredBindings& b, PadTarget t) {
            return In::DescribeBinding(In::Profile::Frame, In::PadFamily::DualShock, t, b.bindings[t]);
        };
        const auto chip = [](PadTarget t) { return Menu::Target{Id::RemapChip, static_cast<int>(t)}; };
        SM::EditControls edit;
        Menu::MenuModel m;
        Menu::MenuView v;
        SM::BuildModel(store, host, 1, &m);
        CHECK(!edit.Editing());
        CHECK(edit.Click({Id::EditControls}, store, host, 1)); // Per-Game
        edit.Fill(store, host, m, v);
        CHECK(v.remap.editing && v.remap.listening == -1);
        CHECK(m.edit_pad.text[static_cast<std::size_t>(PadTarget::Cross)] == "A");
        CHECK(m.edit_pad.left.size() == 7 && m.edit_pad.right.size() == 7 && m.edit_pad.under.size() == 2);
        CHECK(m.devices.list.size() == 1 && m.devices.list[0].name == "Frame Controllers");
        // Cross listens; the first frame only notes what is held; Y is the answer.
        edit.Click(chip(PadTarget::Cross), store, host, 1);
        CHECK(edit.Listening());
        FrameXr::Input::InputFrame in{};
        edit.Frame(store, host, in, true, 0.016f, false);
        in.y = true;
        edit.Frame(store, host, in, true, 0.016f, false);
        CHECK(!edit.Listening());
        CHECK(table(true).own && name(table(true), PadTarget::Cross) == "Y");
        CHECK(name(table(true), PadTarget::Triangle) == "A"); // swapped
        CHECK(!table(false).own && name(table(false), PadTarget::Cross) == "A"); // global as it was
        edit.Fill(store, host, m, v);
        CHECK(m.edit_pad.text[static_cast<std::size_t>(PadTarget::Cross)] == "Y");
        // Reset to Default: the game's table back to the defaults.
        edit.Click({Id::RemapReset}, store, host, 1);
        CHECK(table(true).bindings ==
              In::DefaultBindings(In::Profile::Frame, In::PadFamily::DualShock));
        // B and the right trigger can be given (Circle's and R2's by default); a trigger on
        // Cancel cancels.
        in = {};
        edit.Click(chip(PadTarget::Start), store, host, 1);
        edit.Frame(store, host, in, true, 0.016f, false);
        in.b = true;
        edit.Frame(store, host, in, true, 0.016f, false);
        CHECK(name(table(true), PadTarget::Start) == "B" && name(table(true), PadTarget::Circle) == "Menu");
        in = {};
        edit.Click(chip(PadTarget::Select), store, host, 1);
        edit.Frame(store, host, in, true, 0.016f, false);
        in.hand[1].trigger = 1.0f;
        edit.Frame(store, host, in, true, 0.016f, true); // on Cancel
        CHECK(!edit.Listening() && name(table(true), PadTarget::Select) == "View");
        in = {};
        edit.Click(chip(PadTarget::Select), store, host, 1);
        edit.Frame(store, host, in, true, 0.016f, false);
        in.hand[1].trigger = 1.0f;
        edit.Frame(store, host, in, true, 0.016f, false);
        CHECK(name(table(true), PadTarget::Select) == "Right Trigger" &&
              name(table(true), PadTarget::R2) == "View");
        // A chip pressed again stops listening; the time runs out after 6 s with nothing changed.
        in = {};
        edit.Click(chip(PadTarget::L1), store, host, 1);
        edit.Click(chip(PadTarget::L1), store, host, 1);
        CHECK(!edit.Listening());
        edit.Click(chip(PadTarget::L1), store, host, 1);
        for (int i = 0; i < 400 && edit.Listening(); i++) {
            edit.Frame(store, host, in, true, 0.016f, false);
        }
        CHECK(!edit.Listening() && name(table(true), PadTarget::L1) == "Left Bumper");
        // Global: the global table; the game keeps its own.
        edit.Done();
        CHECK(!edit.Editing());
        edit.Click({Id::EditControls}, store, host, 0);
        edit.Click(chip(PadTarget::Cross), store, host, 0);
        in = {};
        edit.Frame(store, host, in, true, 0.016f, false);
        in.x = true;
        edit.Frame(store, host, in, true, 0.016f, false);
        CHECK(name(table(false), PadTarget::Cross) == "X" && name(table(true), PadTarget::Cross) == "A");
        edit.Click({Id::RemapReset}, store, host, 0);
        CHECK(name(table(false), PadTarget::Cross) == "A" && !table(false).own);
        // Share Buttons: global, on the Qt page's key.
        edit.Click({Id::ShareButtons}, store, host, 0);
        CHECK(store.GetBool(Keys::kShareButtons, false));
        edit.Fill(store, host, m, v);
        CHECK(m.share_buttons);
        // A tab ends it, and so does another game.
        CHECK(!edit.Click({Id::TabButton, 0}, store, host, 0) && !edit.Editing());
        edit.Click({Id::EditControls}, store, host, 1);
        SM::HostState other = host;
        other.game = "GAME-00002";
        edit.Fill(store, other, m, v);
        CHECK(!edit.Editing() && !v.remap.editing);
        // No game: no Edit Controls.
        CHECK(!edit.Click({Id::EditControls}, store, HostFor(UI::Console::PS2, false), 1) ||
              !edit.Editing());
    }

    // ---- PSXR next-controls: Azahar's Saves rows (per game; Every's stops are minutes) and
    // Load State's card from the host ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        SM::HostState host = HostFor(UI::Console::PSP, true);
        Menu::MenuModel m;
        SM::BuildModel(store, host, 1, &m);
        CHECK(!m.autosave && m.autosave_every == 2 && m.autosave_keep == 3); // off, 5 Min, 3
        CHECK(SM::RowShown(m.core, Id::Autosave) && SM::RowShown(m.core, Id::SavesHeader) &&
              SM::RowShown(m.core, Id::AutosaveCard));
        std::vector<SM::Event> events;
        SM::SetSetting(store, host, 1, Id::Autosave, 1, &events); // Per-Game: the game's own
        CHECK(events.size() == 1 && events[0].setting == UI::SettingId::Autosave &&
              events[0].index == 1);
        CHECK(store.GetBool(PerGameKey(Keys::kAutosave, host.game), false));
        CHECK(!store.GetBool(Keys::kAutosave, false));
        SM::SetSetting(store, host, 1, Id::AutosaveEvery, 0, &events); // the first stop
        CHECK(store.GetInt(PerGameKey(Keys::kAutosaveEvery, host.game), 0) == 1);
        SM::SetSetting(store, host, 1, Id::AutosaveKeep, 7, &events);
        CHECK(store.GetDouble(PerGameKey(Keys::kAutosaveKeep, host.game), 0) == 7.0);
        host.autosaves.resize(2);
        host.autosaves[0].id = "GAME-00001.menu.state@5";
        host.undo_load = "Autosave Loaded: 10:22";
        SM::BuildModel(store, host, 1, &m);
        CHECK(m.autosave && m.autosave_every == 0 && m.autosave_keep == 7);
        CHECK(m.autosaves.size() == 2 && m.autosaves[0].id == "GAME-00001.menu.state@5");
        CHECK(m.undo_load == "Autosave Loaded: 10:22");
        // Global: the global values (Autosave off there); another game doesn't have this one's
        SM::BuildModel(store, host, 0, &m);
        CHECK(!m.autosave || m.locked[static_cast<std::size_t>(Id::Autosave)] ==
                                 Menu::Lock::GameValue);
        SM::HostState other = host;
        other.game = "GAME-00002";
        SM::BuildModel(store, other, 1, &m);
        CHECK(!m.autosave && m.autosave_keep == 3);
        // No game: no card
        SM::BuildModel(store, HostFor(UI::Console::PSP, false), 0, &m);
        CHECK(m.autosaves.empty() && !SM::RowShown(m.core, Id::AutosaveCard));
    }

    // ---- Every tab, section and page: words and rows ----
    for (const UI::Console console : {UI::Console::PS1, UI::Console::PS2, UI::Console::PSP}) {
        for (const bool playing : {true, false}) {
            MemorySettingsStore store;
            UI::SetDefaults(store);
            const SM::HostState host = HostFor(console, playing);
            Menu::MenuModel m;
            SM::BuildModel(store, host, 1, &m);
            const std::vector<Menu::Tab> tabs = Menu::RailTabs(m);
            // Azahar's tabs PSXR has rows for: Main while a game runs, Position, Controls,
            // Stats, Settings, Games.
            std::vector<Menu::Tab> want;
            if (playing) {
                want.push_back(Menu::Tab::Main);
            }
            for (const Menu::Tab t : {Menu::Tab::Position, Menu::Tab::Controls, Menu::Tab::Stats,
                                      Menu::Tab::Settings, Menu::Tab::Games}) {
                want.push_back(t);
            }
            std::set<Menu::Tab> got(tabs.begin(), tabs.end());
            CHECK(got == std::set<Menu::Tab>(want.begin(), want.end()));

            Seen seen = LookEverywhere(m);
            CHECK(seen.pages >= 4);
            CHECK(seen.tooltips > 20);
            if (playing) {
                // Global scope with a value of the game's own: the Per-Game lock's words too.
                Menu::MenuModel g;
                store.Set(PerGameKey(Keys::kThreeDDepth, host.game), int64_t{30});
                SM::BuildModel(store, host, 0, &g);
                CHECK(g.locked[static_cast<std::size_t>(Id::Depth3d)] == Menu::Lock::GameValue);
                const Seen in_global = LookEverywhere(g);
                seen.texts.insert(in_global.texts.begin(), in_global.texts.end());
                // The drawn tooltips are in: the Per-Game count and the lock's words.
                const auto drawn = [&seen](const std::string& part) {
                    for (const std::string& t : seen.texts) {
                        if (t.find(part) != std::string::npos) {
                            return true;
                        }
                    }
                    return false;
                };
                CHECK(drawn("Per-Game Value"));
                CHECK(drawn(Menu::ExplainLock(Menu::Lock::GameValue)));
                store.Erase(PerGameKey(Keys::kThreeDDepth, host.game));
            }
            if (playing) {
                // PSXR next-controls: Edit Controls' page, idle and with a chip listening: its
                // words and targets too (the game's controller, not the 3DS's).
                SM::EditControls edit;
                Menu::MenuModel e = m;
                Menu::MenuView ev;
                ev.tab = Menu::Tab::Controls;
                const Controls::PadPicture pad = Controls::GetPadPicture(store, host.profile,
                                                                         host.console, host.game);
                CHECK(edit.Click({Id::EditControls}, store, host, 1));
                edit.Fill(store, host, e, ev);
                CHECK(ev.remap.editing && e.edit_pad.Shown());
                const std::size_t before = seen.ids.size();
                Look(e, ev, &seen, &pad);
                CHECK(seen.ids.count(Id::RemapChip) && seen.ids.count(Id::RemapReset) &&
                      seen.ids.count(Id::RemapDone) && seen.ids.count(Id::ShareButtons));
                CHECK(seen.ids.size() > before);
                edit.Click({Id::RemapChip, static_cast<int>(Input::PadTarget::Cross)}, store, host, 1);
                edit.Fill(store, host, e, ev);
                CHECK(ev.remap.listening == static_cast<int>(Input::PadTarget::Cross));
                Look(e, ev, &seen, &pad);
                CHECK(seen.ids.count(Id::RemapCancel));
                CHECK(seen.texts.count("Press a Button\xE2\x80\xA6"));
            }
            if (playing) {
                // The desktop's Switch to Flat button (PsxrVrHost always has the hook).
                SM::HostState flat_host = host;
                flat_host.can_flat = true;
                Menu::MenuModel f;
                SM::BuildModel(store, flat_host, 1, &f);
                const Seen with_flat = LookEverywhere(f);
                CHECK(with_flat.ids.count(Id::SwitchToFlat));
                seen.texts.insert(with_flat.texts.begin(), with_flat.texts.end());
            }
            if (std::getenv("SHARED_MENU_TEXTS") && playing && console == UI::Console::PSP) {
                for (const std::string& t : seen.texts) {
                    std::printf("text: %s\n", t.c_str());
                }
            }
            for (const std::string& t : seen.texts) {
                if (std::regex_search(t, kBanned)) {
                    std::printf("%s%s: \"%s\" is another console's or Azahar's\n",
                                ConsoleName(console), playing ? "" : " (no game)", t.c_str());
                    ++g_failed;
                }
            }
            for (const Id id : seen.ids) {
                if (!Navigation(id) && SM::FindRow(id) == nullptr) {
                    std::printf("%s%s: %s (%d) shows with nothing behind it\n",
                                ConsoleName(console), playing ? "" : " (no game)",
                                Menu::LabelFor(id).c_str(), static_cast<int>(id));
                    ++g_failed;
                }
            }
            if (playing) {
                // The rows the table has show for a game whose core draws 3D.
                for (const Id id : {Id::QuickSave, Id::QuickLoad, Id::SaveState, Id::LoadState,
                                    Id::Screenshot, Id::Restart, Id::CloseGame, Id::MenuPausesGame,
                                    Id::Depth3d, Id::Synthetic3d, Id::HudDepth, Id::Convergence}) {
                    if (!seen.ids.count(id)) {
                        std::printf("%s: %s doesn't show\n", ConsoleName(console),
                                    Menu::LabelFor(id).c_str());
                        ++g_failed;
                    }
                }
                CHECK(!seen.ids.count(Id::SwitchToFlat)); // no host for it here
            } else {
                CHECK(!seen.ids.count(Id::QuickSave)); // no Main tab without a game
            }
        }
    }

    // ---- PSXR online: the Online tab, with the session only ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        Menu::MenuModel m;
        SM::BuildModel(store, HostFor(UI::Console::PS1, false), 1, &m);
        const auto has_tab = [&m] {
            const std::vector<Menu::Tab> tabs = Menu::RailTabs(m);
            return std::find(tabs.begin(), tabs.end(), Menu::Tab::Host) != tabs.end();
        };
        SM::OnlinePage online;
        online.Fill(m, true);
        CHECK(!has_tab());
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "psxr-shared-menu-online";
        std::filesystem::remove_all(dir);
        PSXR::VR::Online::SetDataDir(dir.string());
        PSXR::VR::Online::RomM::Init({});
        online.Fill(m, true);
        CHECK(has_tab());
        const auto first = m.host_page;
        online.Fill(m, true);
        CHECK(m.host_page == first); // the same page while nothing changes: the menu isn't drawn again
        Menu::MenuView v;
        v.tab = Menu::Tab::Host;
        Seen seen;
        Look(m, v, &seen);
        CHECK(seen.ids.count(Id::HostItem));
        CHECK(seen.texts.count("SteamGridDB Key") && seen.texts.count("Server"));
        CHECK(m.host_page->Tip(SM::OnlinePage::Games) == "Add a server first.");
        // The greyed Games row does nothing; a key shows as Remove, and Remove takes it off.
        online.Click({Id::HostItem, SM::OnlinePage::Games});
        CHECK(!online.OnGames());
        PSXR::VR::Online::SetSteamGridDbKey("not-a-real-key");
        online.Fill(m, true);
        CHECK(m.host_page != first);
        Seen with_key;
        Look(m, v, &with_key);
        CHECK(with_key.texts.count("Remove"));
        online.Click({Id::HostItem, SM::OnlinePage::CoverKey});
        CHECK(PSXR::VR::Online::SteamGridDbKey().empty());
        for (const std::string& t : seen.texts) {
            CHECK(!std::regex_search(t, kBanned));
        }
        // PSXR achievements: its rows with its session only, greyed till the sign-in
        CHECK(!seen.texts.count("RetroAchievements"));
        PSXR::VR::Achievements::Init({.version = "0", .settings = &store, .unlock_sound = {}, .hardcore_changed = {}});
        online.Fill(m, true);
        Seen ra;
        Look(m, v, &ra);
        for (const char* text : {"RetroAchievements", "Account", "Sign In", "Achievements", "Hardcore Mode", "Pop-Ups",
                                 "This Game's Achievements"}) {
            CHECK(ra.texts.count(text));
        }
        CHECK(!ra.texts.count("Unlock Sound")); // no file for it here
        CHECK(m.host_page->list_h > Menu::kPanelH); // it scrolls
        CHECK(m.host_page->Tip(SM::OnlinePage::Hardcore) == "Sign in first.");
        online.Click({Id::HostItem, SM::OnlinePage::Hardcore});
        online.Click({Id::HostItem, SM::OnlinePage::ShowList});
        CHECK(!store.GetBool(Keys::kAchievementsHardcore, false) && online.Showing() == SM::OnlinePage::On::First);
        for (const std::string& t : ra.texts) {
            CHECK(!std::regex_search(t, kBanned));
        }
        PSXR::VR::Achievements::Shutdown();
        PSXR::VR::Online::RomM::Shutdown();
        std::filesystem::remove_all(dir);
    }

    // ---- PSXR achievements: Hardcore Mode greys the loads and the cheats, and says why ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        SM::HostState host = HostFor(UI::Console::PSP, true);
        host.quick_save = true;
        Menu::MenuModel m;
        for (const bool hardcore : {false, true}) {
            host.hardcore = hardcore;
            SM::BuildModel(store, host, 0, &m);
            for (const Id id : {Id::QuickLoad, Id::LoadState, Id::Cheat}) {
                CHECK((m.locked[static_cast<std::size_t>(id)] != Menu::Lock::None) == hardcore);
            }
            CHECK(m.locked[static_cast<std::size_t>(Id::SaveState)] == Menu::Lock::None);
        }
        Menu::MenuView v;
        v.tab = Menu::Tab::Main;
        v.tooltip = Id::LoadState;
        Seen seen;
        Look(m, v, &seen);
        CHECK(seen.texts.count("Off in Hardcore Mode."));
    }

    // ---- PSXR online: the keyboard for a key: no capital first, dots in its field ----
    {
        FrameXr::Swkbd::Spec spec;
        spec.max_length = 10;
        spec.buttons = {{"Cancel", 0, false}, {"Done", 1, true}};
        FrameXr::Swkbd::Model plain{spec};
        spec.no_capital = true;
        FrameXr::Swkbd::Model key{spec};
        const auto q = [](FrameXr::Swkbd::Model& model) {
            const auto& r = model.GetLayout().keys.at(0).r;
            model.Press(model.KeyAt(r.Cx(), r.Cy()));
            return model.TextUtf8();
        };
        CHECK(q(plain) == "Q");
        CHECK(q(key) == "q");
    }

    // ---- A core without 3D: no 3D rows ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        SM::HostState host = HostFor(UI::Console::PS1, true);
        host.three_d.has_3d = false;
        host.three_d.geometry = false;
        host.three_d.zbuffer = false;
        Menu::MenuModel m;
        SM::BuildModel(store, host, 1, &m);
        const Seen seen = LookEverywhere(m);
        for (const Id id : {Id::Synthetic3d, Id::Depth3d, Id::HoloWindow, Id::HudDepth, Id::Convergence,
                            Id::CameraZoom}) {
            CHECK(!seen.ids.count(id));
        }
        CHECK(seen.ids.count(Id::LayerDepth)); // a 2D game: its layers instead
    }

    // ---- The 3D block's order (vr_shared 0170, the owner's), and one block a game ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        store.Set(Keys::kLayerSeparation, int64_t{6});
        SM::HostState host = HostFor(UI::Console::PS1, true);
        const auto order = [&](const SM::HostState& h) {
            Menu::MenuModel m;
            SM::BuildModel(store, h, 1, &m);
            std::vector<Id> out;
            for (const Id id : Menu::RowIds(Menu::Tab::Settings, m, Menu::SettingsSection::Graphics)) {
                switch (id) {
                case Id::HostGameType:
                case Id::LayerDepth: case Id::StereoStyle: case Id::DominantEye: case Id::InvertDepth:
                case Id::DepthEdges: case Id::Synthetic3d: case Id::Depth3d: case Id::HoloWindow:
                case Id::HudDepth: case Id::Convergence: case Id::CameraZoom: case Id::ExperimentalHeader:
                    out.push_back(id);
                    break;
                default:
                    break;
                }
            }
            return out;
        };
        host.three_d.known = true;
        host.three_d.has_3d = true;
        CHECK(order(host) == std::vector<Id>({Id::HostGameType, Id::Synthetic3d, Id::Depth3d, Id::HoloWindow,
                                              Id::HudDepth, Id::Convergence, Id::CameraZoom, Id::DominantEye}));
        host.three_d.has_3d = false;
        host.layers_ok = true;
        CHECK(order(host) == std::vector<Id>({Id::HostGameType, Id::LayerDepth, Id::StereoStyle, Id::DominantEye,
                                              Id::InvertDepth, Id::DepthEdges}));
        // Game Type (vr_shared 0171): PS1 games only, the game's own in both scopes.
        CHECK(Menu::LabelFor(Id::HostGameType) == "Game Type");
        CHECK(Menu::OptionsFor(Id::HostGameType) == std::vector<std::string>({"Auto", "2D", "3D"}));
        {
            Menu::MenuModel psp;
            SM::BuildModel(store, HostFor(UI::Console::PSP, true), 1, &psp);
            CHECK(!LookEverywhere(psp).ids.count(Id::HostGameType));
            Menu::MenuModel none;
            SM::BuildModel(store, HostFor(UI::Console::PS1, false), 0, &none);
            CHECK(!LookEverywhere(none).ids.count(Id::HostGameType));
            std::vector<SM::Event> picked;
            SM::SetSetting(store, host, 0, Id::HostGameType, 2, &picked);
            CHECK(store.GetInt(PerGameKey(Keys::kGameType, host.game), 0) == Keys::kGameType3D);
            for (const int scope : {0, 1}) {
                Menu::MenuModel m;
                SM::BuildModel(store, host, scope, &m);
                CHECK(m.game_type == 2);
                CHECK(m.locked[static_cast<std::size_t>(Id::HostGameType)] == Menu::Lock::None);
            }
        }
        // 3D Depth with 3D Conversion Off (the owner's Dragon Quest VIII): the slider turns it on, and
        // the row shows it.
        host.three_d.has_3d = true;
        const std::string key = PerGameKey(Keys::kThreeDConversion, host.game);
        store.Set(key, int64_t{Keys::kThreeDOff});
        std::vector<SM::Event> events;
        SM::SetSetting(store, host, 1, Id::Depth3d, 40, &events);
        Menu::MenuModel m;
        SM::BuildModel(store, host, 1, &m);
        CHECK(m.synthetic_3d == Keys::kThreeDGeometry && m.depth_3d == 40);
    }

    // ---- Graphics on pages (vr_shared 0180): the short list and its three pages as proposed; every
    // row the section has is drawn on one of them, once, whatever drops down; seven rows need no
    // scrolling ----
    {
        const auto host_for = [](UI::Console console, bool is_3d) {
            SM::HostState h = HostFor(console, true);
            h.three_d.has_3d = h.game_3d = is_3d;
            h.layers_ok = !is_3d;
            h.refresh_rates = 7;
            h.can_foveate = true;
            h.lossless_dll = true;
            return h;
        };
        const std::vector<Id> links{Id::More3dSettings, Id::PictureSettings, Id::PerformanceSettings};
        for (const UI::Console console : {UI::Console::PS1, UI::Console::PS2, UI::Console::PSP}) {
            for (const bool is_3d : {true, false}) {
                // 0: as installed; 1: everything that drops rows down is on; 2: the same with the
                // Diorama, a Custom shader and Z-Buffer 3D
                for (int set = 0; set < 3; set++) {
                    MemorySettingsStore store;
                    UI::SetDefaults(store);
                    SM::HostState host = host_for(console, is_3d);
                    if (set > 0) {
                        host.gaze_available = true;
                        store.Set(Keys::kShader, int64_t{set == 1 ? 8 : 7});
                        store.Set(Keys::kSuperResolution, int64_t{1});
                        store.Set(Keys::kFrameGen, int64_t{1});
                        store.Set("VR/foveated_rendering", int64_t{2});
                        store.Set(Keys::kLayerSeparation, int64_t{3});
                        store.Set(Keys::kStereoStyle, int64_t{set == 2 ? 1 : 0});
                        store.Set(Keys::kThreeDConversion,
                                  int64_t{set == 2 ? Keys::kThreeDZBuffer : Keys::kThreeDGeometry});
                        store.Set(Keys::kEyeTrackedConvergence, true);
                    }
                    for (const int scope : {0, 1}) {
                        Menu::MenuModel m;
                        SM::BuildModel(store, host, scope, &m);
                        const std::vector<Id> all =
                            Menu::RowIds(Menu::Tab::Settings, m, Menu::SettingsSection::Graphics);
                        std::vector<Id> found;
                        for (const Menu::Page p : {Menu::Page::Tabs, Menu::Page::More3d,
                                                   Menu::Page::Picture, Menu::Page::Performance}) {
                            const std::vector<Id> want = Menu::DrawnRowIds(m, p);
                            const std::vector<Id> panel = RowsOnPanel(m, p);
                            std::set<Id> drawn(panel.begin(), panel.end());
                            drawn.erase(Id::None);
                            CHECK(drawn == std::set<Id>(want.begin(), want.end()));
                            for (const Id id : want) {
                                if (Menu::PageOf(id) == Menu::Page::Tabs) {
                                    found.push_back(id);
                                } else { // a page's row is on the section's list, while the page has rows
                                    CHECK(p == Menu::Page::Tabs);
                                    CHECK(!Menu::DrawnRowIds(m, Menu::PageOf(id)).empty());
                                }
                            }
                        }
                        std::vector<Id> sorted = all;
                        std::sort(sorted.begin(), sorted.end());
                        std::sort(found.begin(), found.end());
                        CHECK(found == sorted); // each once, none lost
                        for (const Id id : links) {
                            const bool on_list = [&] {
                                const auto top = Menu::DrawnRowIds(m, Menu::Page::Tabs);
                                return std::find(top.begin(), top.end(), id) != top.end();
                            }();
                            CHECK(on_list == !Menu::DrawnRowIds(m, Menu::PageOf(id)).empty());
                        }
                    }
                }
                // The proposal's lists, as installed (a 2D game with Layer Separation above 0).
                MemorySettingsStore store;
                UI::SetDefaults(store);
                if (!is_3d) {
                    store.Set(Keys::kLayerSeparation, int64_t{3});
                }
                Menu::MenuModel m;
                SM::BuildModel(store, host_for(console, is_3d), 1, &m);
                const std::vector<Id> top = Menu::DrawnRowIds(m, Menu::Page::Tabs);
                const std::vector<Id> more = Menu::DrawnRowIds(m, Menu::Page::More3d);
                CHECK(top == (is_3d ? std::vector<Id>{Id::InternalResolution, Id::Shader, Id::Synthetic3d,
                                                      Id::Depth3d, Id::More3dSettings,
                                                      Id::PictureSettings, Id::PerformanceSettings}
                                    : std::vector<Id>{Id::InternalResolution, Id::Shader, Id::LayerDepth,
                                                      Id::StereoStyle, Id::More3dSettings,
                                                      Id::PictureSettings, Id::PerformanceSettings}));
                float max_scroll = -1.0f;
                RowsOnPanel(m, Menu::Page::Tabs, &max_scroll);
                CHECK(max_scroll == 0.0f);
                const auto has = [](const std::vector<Id>& rows, Id id) {
                    return std::find(rows.begin(), rows.end(), id) != rows.end();
                };
                CHECK(has(more, Id::HostGameType) == (console == UI::Console::PS1));
                CHECK(has(more, Id::DominantEye) && has(more, Id::DepthEdges) == !is_3d);
                CHECK(Menu::DrawnRowIds(m, Menu::Page::Picture) ==
                      (std::vector<Id>{Id::TextureFilter, Id::SuperResolution}));
                const std::vector<Id> speed = Menu::DrawnRowIds(m, Menu::Page::Performance);
                CHECK(speed.size() > 3 && speed.front() == Id::DynamicResolution &&
                      speed.back() == Id::MotionClarityNormal);
                CHECK(!m.dynamic_resolution); // no default changed
                if (!is_3d) { // Layer Separation at 0, the default: 3D Style isn't there, and only
                              // PS1 (Game Type) has something behind More 3D Settings
                    MemorySettingsStore fresh;
                    UI::SetDefaults(fresh);
                    Menu::MenuModel d;
                    SM::BuildModel(fresh, host_for(console, false), 1, &d);
                    std::vector<Id> want{Id::InternalResolution, Id::Shader, Id::LayerDepth};
                    if (console == UI::Console::PS1) {
                        want.push_back(Id::More3dSettings);
                    }
                    want.insert(want.end(), {Id::PictureSettings, Id::PerformanceSettings});
                    CHECK(Menu::DrawnRowIds(d, Menu::Page::Tabs) == want);
                }
                CHECK(store.GetInt(Keys::kLayerSeparation, -1) == (is_3d ? 0 : 3));
            }
        }
        // Per-Game: a page's row counts the game's own values behind it; Use Global Values for All
        // clears the page's on a page, all of the section's on its list. The locks are the rows' own.
        MemorySettingsStore store;
        UI::SetDefaults(store);
        const SM::HostState host = host_for(UI::Console::PS2, true);
        const auto own = [&](const char* key) {
            SettingValue v;
            return store.Get(PerGameKey(key, host.game), &v);
        };
        const auto set_own = [&] {
            store.Set(PerGameKey(Keys::kHudDepth, host.game), 5.0);
            store.Set(PerGameKey(Keys::kConvergence, host.game), 5.0);
            store.Set(PerGameKey(Keys::kSuperResolution, host.game), int64_t{1});
        };
        set_own();
        Menu::MenuModel m;
        for (const int scope : {0, 1}) {
            SM::BuildModel(store, host, scope, &m);
            CHECK((m.locked[static_cast<std::size_t>(Id::HudDepth)] == Menu::Lock::GameValue) == (scope == 0));
        }
        const auto count = [&](Menu::Page p) {
            return Menu::GameValueRows(m, Menu::Tab::Settings, Menu::SettingsSection::Graphics,
                                       Menu::ModsSegment::Mods, p).size();
        };
        CHECK(count(Menu::Page::Tabs) == 3 && count(Menu::Page::More3d) == 2 &&
              count(Menu::Page::Picture) == 1 && count(Menu::Page::Performance) == 0);
        const Seen seen = LookEverywhere(m);
        CHECK(seen.texts.count("2 Per-Game Values Set") && seen.texts.count("1 Per-Game Value Set") &&
              seen.texts.count("3 Per-Game Values Set"));
        SM::Panel panel(store, 1.0f);
        panel.ClickForTest(host, {Id::TabButton, static_cast<int>(Menu::Tab::Settings)});
        panel.ClickForTest(host, {Id::SettingsSection, static_cast<int>(Menu::SettingsSection::Graphics)});
        panel.ClickForTest(host, {Id::More3dSettings});
        CHECK(panel.View().page == Menu::Page::More3d && Menu::OnRowsPage(panel.View()));
        panel.ClickForTest(host, {Id::ScopeMore});
        panel.ClickForTest(host, {Id::ScopeMore, 0});
        CHECK(!own(Keys::kHudDepth) && !own(Keys::kConvergence) && own(Keys::kSuperResolution));
        panel.ClickForTest(host, {Id::SlotsBack});
        CHECK(panel.View().page == Menu::Page::Tabs && panel.View().section == Menu::SettingsSection::Graphics);
        set_own();
        panel.ClickForTest(host, {Id::ScopeMore});
        panel.ClickForTest(host, {Id::ScopeMore, 0});
        CHECK(!own(Keys::kHudDepth) && !own(Keys::kConvergence) && !own(Keys::kSuperResolution));
        // Another tab, and back: the section's list.
        panel.ClickForTest(host, {Id::PerformanceSettings});
        panel.ClickForTest(host, {Id::TabButton, static_cast<int>(Menu::Tab::Main)});
        CHECK(panel.View().page == Menu::Page::Tabs);
    }

    // ---- The pages by the controllers (MenuPanel::Frame): the beam opens one, its rows are written,
    // the stick scrolls it, B and the back arrow go back one page with the list where it was, and
    // only the next B continues the game ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        store.Set(Keys::kShader, int64_t{8}); // Strength and Curvature: nine rows, a list that scrolls
        store.Set(Keys::kFrameGen, int64_t{1});
        SM::HostState host = HostFor(UI::Console::PS2, true);
        host.refresh_rates = 7;
        host.lossless_dll = true;
        SM::Panel panel(store, 1.0f);
        SM::Fx::Posef at{{0, 0, 0, 1}, {0, 0, -1}};
        panel.Open(at, 1.0f, Menu::Tab::Settings);
        SM::Fx::InputFrame in{};
        int64_t now = 1;
        std::vector<SM::Event> events;
        const auto frame = [&](int n) {
            for (int i = 0; i < n; i++) {
                SM::Panel::Output out;
                now += 11'000'000;
                for (SM::Event& e : panel.Frame(host, in, true, now, &out)) {
                    events.push_back(std::move(e));
                }
            }
        };
        // What shows is drawn on the panel's own thread: frames until its layout has `id`.
        const auto drawn = [&](Id id) {
            for (int i = 0; i < 500; i++) {
                frame(1);
                for (const Menu::MenuLayout::Hit& h : panel.Layout().hits) {
                    if (h.t.id == id) {
                        return true;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
            }
            return false;
        };
        const auto settle = [&] { // every drawing asked for is in
            for (int i = 0; i < 20; i++) {
                frame(1);
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
        };
        const auto press = [&](Id id, int index = -1) { // the right beam on it, trigger and let go
            for (const Menu::MenuLayout::Hit& h : panel.Layout().hits) {
                if (h.t.id == id && h.t.index == index) {
                    auto& hand = in.hand[1];
                    hand.active = true;
                    hand.aim = {{0, 0, 0, 1},
                                {(h.r.Cx() / Menu::kPanelW - 0.5f), (0.5f - h.r.Cy() / Menu::kPanelH) *
                                                                        Menu::kPanelH / Menu::kPanelW, 0}};
                    frame(2);
                    hand.trigger = 1.0f;
                    frame(2);
                    hand.trigger = 0.0f;
                    frame(1);
                    return true;
                }
            }
            return false;
        };
        const auto tap_b = [&] {
            in.b = true;
            frame(1);
            in.b = false;
            frame(1);
        };
        const auto scroll = [&] { return panel.View().scroll[static_cast<std::size_t>(Menu::Tab::Settings)]; };
        frame(2);
        CHECK(drawn(Id::SettingsSection));
        CHECK(press(Id::SettingsSection, static_cast<int>(Menu::SettingsSection::Graphics)));
        CHECK(drawn(Id::Shader));
        CHECK(panel.Layout().max_scroll > 0.0f);
        in.hand[0].stick.y = -1.0f; // down the list, to its end
        for (int i = 0; i < 400 && scroll() < panel.Layout().max_scroll; i++) {
            frame(1);
        }
        in.hand[0].stick.y = 0.0f;
        settle();
        const float list_at = scroll();
        CHECK(list_at > 0.0f && list_at == panel.Layout().max_scroll);
        // Picture: a short page (nothing to scroll), then B.
        CHECK(drawn(Id::PictureSettings) && press(Id::PictureSettings));
        CHECK(panel.View().page == Menu::Page::Picture);
        CHECK(drawn(Id::SuperResolution));
        settle();
        CHECK(panel.Layout().max_scroll == 0.0f);
        auto keys = Written(store, [&] { CHECK(press(Id::SuperResolution, 1)); });
        CHECK(keys == std::vector<std::string>{PerGameKey(Keys::kSuperResolution, host.game)});
        events.clear();
        tap_b();
        CHECK(panel.View().page == Menu::Page::Tabs && scroll() == list_at);
        settle();
        CHECK(scroll() == list_at && events.empty()); // still in the menu, the list where it was
        // Performance: its own scroll, by the stick; the back arrow; its row's write.
        CHECK(drawn(Id::PerformanceSettings) && press(Id::PerformanceSettings));
        CHECK(drawn(Id::DynamicResolution));
        keys = Written(store, [&] { CHECK(press(Id::DynamicResolution)); });
        CHECK(keys.size() == 1 && keys[0].find(Keys::kDynamicResolution) != std::string::npos);
        settle();
        in.hand[1].stick.y = -1.0f;
        frame(60);
        in.hand[1].stick.y = 0.0f;
        settle();
        const float page_at = panel.View().page_scroll[static_cast<std::size_t>(Menu::Page::Performance)];
        CHECK(page_at > 0.0f && scroll() == list_at);
        CHECK(press(Id::SlotsBack));
        CHECK(panel.View().page == Menu::Page::Tabs);
        settle();
        CHECK(scroll() == list_at);
        // Import Lossless.dll on Performance: the file browser over the page, its entries under the
        // beam; B and its own arrow close it, and the page and the list are where they were.
        host.lossless_dll = false;
        CHECK(drawn(Id::PerformanceSettings) && press(Id::PerformanceSettings));
        CHECK(drawn(Id::SlotsBack));
        settle();
        const auto page_scroll = [&] {
            return panel.View().page_scroll[static_cast<std::size_t>(Menu::Page::Performance)];
        };
        const auto import_shown = [&] {
            for (const Menu::MenuLayout::Hit& h : panel.Layout().hits) {
                if (h.t.id == Id::ImportLosslessDll && h.r.y0 >= 100.0f && h.r.y1 <= 540.0f) {
                    return true;
                }
            }
            return false;
        };
        CHECK(page_scroll() > 0.0f); // where it was left above
        CHECK(import_shown());
        const float import_at = page_scroll();
        Menu::ModsTabModel mods;
        for (const bool by_arrow : {false, true}) {
            Mods::TheBus().Take();
            CHECK(press(Id::ImportLosslessDll));
            const auto asked = Mods::TheBus().Take();
            CHECK(asked.size() == 1 && asked[0].command == Mods::Command::InstallFromZip &&
                  (asked[0].value & 0xff) == static_cast<int>(Menu::ZipTarget::LosslessDll));
            mods.zip.open = mods.zip.browse = true; // the mods service's answer
            mods.zip.folder = "/games";
            mods.zip.target = Menu::ZipTarget::LosslessDll;
            mods.zip.entries.resize(3);
            for (std::size_t i = 0; i < mods.zip.entries.size(); i++) {
                mods.zip.entries[i].name = "Folder " + std::to_string(i);
            }
            Mods::TheBus().Publish(mods, {});
            CHECK(drawn(Id::ZipEntry) && drawn(Id::ZipBack));
            settle();
            CHECK(!import_shown() && panel.View().page == Menu::Page::Performance);
            CHECK(press(Id::ZipEntry, 1));
            CHECK(Mods::TheBus().Take().size() == 1);
            if (by_arrow) {
                CHECK(press(Id::ZipBack));
            } else {
                tap_b();
            }
            const auto closed = Mods::TheBus().Take();
            CHECK(closed.size() == 1 && closed[0].command == Mods::Command::ZipClose);
            CHECK(panel.View().page == Menu::Page::Performance); // the browser first, not the page
            mods.zip = {};
            Mods::TheBus().Publish(mods, {});
            settle();
            CHECK(panel.View().page == Menu::Page::Performance && page_scroll() == import_at);
            CHECK(import_shown());
        }
        tap_b();
        settle();
        CHECK(panel.View().page == Menu::Page::Tabs && scroll() == list_at);
        // More 3D Settings, a menu open over the list, and B: the menu, the page, the game, in turn.
        CHECK(drawn(Id::More3dSettings) && press(Id::More3dSettings));
        CHECK(drawn(Id::DominantEye));
        CHECK(press(Id::ScopeMore, Menu::kLabelIndex) || press(Id::ScopeMore));
        events.clear();
        tap_b();
        if (panel.View().page != Menu::Page::Tabs) { // it had the scope's menu open
            tap_b();
        }
        CHECK(panel.View().page == Menu::Page::Tabs && events.empty());
        settle();
        CHECK(scroll() == list_at);
        tap_b();
        CHECK(events.size() == 1 && events[0].action == SM::Action::Continue);
        // The game's end takes a page's rows: the list again, not an empty page.
        CHECK(drawn(Id::More3dSettings) && press(Id::More3dSettings));
        host.three_d.has_3d = false;
        frame(1);
        CHECK(panel.View().page == Menu::Page::Tabs);
    }

    // ---- A DualSense alone: to Edit Controls, its page, Cross given Circle, Open Menu the PS
    // button, Use This Device off, and out ----
    {
        namespace In = PSXR::VR::Input;
        using In::PadTarget;
        MemorySettingsStore store;
        UI::SetDefaults(store);
        SM::HostState host = HostFor(UI::Console::PS2, true);
        In::GamepadState ds5;
        ds5.device = "SDL-0";
        ds5.name = "DualSense Wireless Controller";
        ds5.vendor = 0x054c;
        ds5.product = 0x0ce6;
        ds5.type = 6;
        host.gamepads = {ds5};
        SM::Panel panel(store, 1.0f);
        panel.Open({{0, 0, 0, 1}, {0, 0, -1}}, 1.0f, Menu::Tab::Main);
        const SM::Fx::InputFrame in{};
        In::MenuPad pad;
        int64_t now = 1;
        const auto frame = [&](int n) {
            for (int i = 0; i < n; i++) {
                SM::Panel::Output out;
                now += 11'000'000;
                panel.Frame(host, in, true, now, &out, pad);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        };
        const auto tap = [&](bool In::MenuPad::*button) {
            pad.*button = true;
            frame(3);
            pad.*button = false;
            frame(25); // and what it changed is drawn
        };
        const auto focus = [&] { return panel.View().hover; };
        // The shortest way there by the D-pad, as a player sees it.
        const auto go = [&](Menu::Target to) {
            using Menu::Focus::Dir;
            for (int step = 0; step < 30 && focus() != to; step++) {
                const auto hits = SM::PadTargets(panel.Layout(), panel.Model(), panel.View());
                const int at = SM::PadFind(hits, focus()), end = SM::PadFind(hits, to);
                if (at < 0 || end < 0) {
                    return false;
                }
                std::vector<std::pair<int, Dir>> came(hits.size(), {-1, Dir::None});
                std::vector<int> next{at};
                for (std::size_t i = 0; i < next.size() && came[static_cast<std::size_t>(end)].first < 0; i++) {
                    for (const Dir dir : {Dir::Up, Dir::Down, Dir::Left, Dir::Right}) {
                        const int n = SM::PadStep(hits, hits[static_cast<std::size_t>(next[i])], dir,
                                                  static_cast<int>(panel.View().tab));
                        if (n >= 0 && n != at && came[static_cast<std::size_t>(n)].first < 0) {
                            came[static_cast<std::size_t>(n)] = {next[i], dir};
                            next.push_back(n);
                        }
                    }
                }
                int i = end;
                while (i >= 0 && came[static_cast<std::size_t>(i)].first != at) {
                    i = came[static_cast<std::size_t>(i)].first;
                }
                if (i < 0) {
                    return false;
                }
                const Dir dir = came[static_cast<std::size_t>(i)].second;
                tap(dir == Dir::Up     ? &In::MenuPad::up
                    : dir == Dir::Down ? &In::MenuPad::down
                    : dir == Dir::Left ? &In::MenuPad::left
                                       : &In::MenuPad::right);
                if (std::getenv("PSXR_TEST_FOCUS")) {
                    std::printf("%s to %d,%d\n", dir == Dir::Up ? "up" : dir == Dir::Down ? "down" : dir == Dir::Left ? "left" : "right",
                                static_cast<int>(focus().id), focus().index);
                }
            }
            return focus() == to;
        };
        const auto pick = [&](Id id, int index = -1) {
            const bool there = go({id, index});
            tap(&In::MenuPad::accept);
            return there;
        };
        const auto press = [&](int hand, In::Control control) { // the pad's button, for a chip
            frame(3);
            (hand ? host.gamepads[0].held.right : host.gamepads[0].held.left).buttons = In::Bit(control);
            pad.back = control == In::kB; // as the shell gives it to the menu too
            frame(3);
            host.gamepads[0].held = {};
            pad.back = false;
            frame(25);
        };
        const auto name = [&](PadTarget t) {
            return In::DescribeGamepadBinding(
                ds5, In::ReadGamepadBindings(store, "054c0ce6", In::PadFamily::DualShock, host.game).bindings[t]);
        };
        frame(40);
        for (int i = 0; i < 12 && panel.View().tab != Menu::Tab::Controls; i++) {
            tap(&In::MenuPad::next_tab);
        }
        CHECK(panel.View().tab == Menu::Tab::Controls);
        CHECK(pick(Id::EditControls));
        CHECK(panel.View().remap.editing);
        CHECK(panel.Model().devices.list.size() == 2 && panel.Model().devices.selected == 0);
        CHECK(pick(Id::EditDevice, 1));
        CHECK(panel.Model().devices.selected == 1);
        CHECK(panel.Model().edit_pad.text[static_cast<std::size_t>(PadTarget::Cross)] == "Cross");
        CHECK(panel.Model().edit_pad.text[static_cast<std::size_t>(PadTarget::OpenMenu)] == "Open Menu: None");
        CHECK(pick(Id::RemapChip, static_cast<int>(PadTarget::Cross)));
        CHECK(panel.Listening());
        press(1, In::kB);
        CHECK(!panel.Listening() && panel.View().remap.editing); // B was the answer, not Back
        CHECK(name(PadTarget::Cross) == "Circle" && name(PadTarget::Circle) == "Cross");
        CHECK(pick(Id::RemapChip, static_cast<int>(PadTarget::OpenMenu)));
        press(1, In::kGuide);
        CHECK(name(PadTarget::OpenMenu) == "PS");
        CHECK(pick(Id::UseDevice));
        CHECK(!In::GetUseGamepad(store, "054c0ce6") && !panel.Model().devices.list[1].enabled);
        CHECK(pick(Id::UseDevice) && In::GetUseGamepad(store, "054c0ce6"));
        CHECK(In::ReadBindings(store, In::Profile::Frame, In::PadFamily::DualShock, host.game).bindings ==
              In::DefaultBindings(In::Profile::Frame, In::PadFamily::DualShock));
        host.gamepads.clear(); // unplugged: the headset's page
        frame(25);
        CHECK(panel.View().remap.editing && panel.Model().devices.list.size() == 1 &&
              panel.Model().devices.selected == 0);
        tap(&In::MenuPad::back);
        CHECK(!panel.View().remap.editing && panel.View().tab == Menu::Tab::Controls);
    }

    // ---- PSXR's 3D locks read the scope's values: the game's 3D Conversion in Per-Game ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        SM::HostState host = HostFor(UI::Console::PSP, true);
        host.three_d.geometry_hud_depth = false; // PPSSPP: no HUD Depth in Geometry 3D
        store.Set(Keys::kThreeDConversion, Keys::kThreeDGeometry);
        store.Set(PerGameKey(Keys::kThreeDConversion, host.game), Keys::kThreeDZBuffer);
        Menu::MenuModel per_game;
        SM::BuildModel(store, host, 1, &per_game);
        CHECK(LookEverywhere(per_game).ids.count(Id::HudDepth));  // the game's Z-Buffer 3D
        Menu::MenuModel global;
        SM::BuildModel(store, host, 0, &global);
        // The global Geometry 3D: shown, locked with PSXR's reason (Azahar's Lock).
        CHECK(global.locked[static_cast<std::size_t>(Id::HudDepth)] ==
              static_cast<Menu::Lock>(Menu::kHostLock + static_cast<uint8_t>(UI::Lock::Not3DMode)));
        CHECK(LookEverywhere(per_game).ids.count(Id::MenuPausesGame)); // a global row, Per-Game
    }

    // ---- What a click writes (MenuPanel::Click): the row's key for the game, nothing else ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        const SM::HostState host = HostFor(UI::Console::PSP, true);
        SM::Panel panel(store, 1.0f);
        const std::string key = PerGameKey(Keys::kThreeDConversion, host.game);
        // Per-Game (the menu opens on it): 3D Conversion Off, then Geometry 3D again.
        std::vector<SM::Event> events;
        auto keys = Written(store, [&] { events = panel.ClickForTest(host, {Id::Synthetic3d, 0}); });
        CHECK(keys == std::vector<std::string>{key});
        CHECK(store.GetInt(key, -1) == Keys::kThreeDOff);
        CHECK(events.size() == 1 && events[0].action == SM::Action::SettingChanged &&
              events[0].setting == UI::SettingId::ThreeDConversion);
        CHECK(panel.Model().synthetic_3d == 0);
        keys = Written(store, [&] { panel.ClickForTest(host, {Id::Synthetic3d, 2}); });
        CHECK(keys == std::vector<std::string>{key});
        CHECK(store.GetInt(key, -1) == Keys::kThreeDGeometry);
        CHECK(panel.Model().synthetic_3d == 2);
        // Global: the global key.
        panel.ClickForTest(host, {Id::Scope, 0});
        keys = Written(store, [&] { panel.ClickForTest(host, {Id::Synthetic3d, 1}); });
        CHECK(keys == std::vector<std::string>{Keys::kThreeDConversion});
        CHECK(store.GetInt(Keys::kThreeDConversion, -1) == Keys::kThreeDZBuffer);
        // Menu Pauses Game (a switch): its key, flipped.
        const bool pauses = store.GetBool(Keys::kMenuPausesGame, true);
        keys = Written(store, [&] { panel.ClickForTest(host, {Id::MenuPausesGame}); });
        CHECK(keys.size() == 1 && keys[0].find(Keys::kMenuPausesGame) != std::string::npos);
        // Sliders (the value a drag lets go at): 3D Depth, HUD Depth, Convergence.
        std::vector<SM::Event> ev;
        SM::SetSetting(store, host, 0, Id::Depth3d, 35, &ev);
        CHECK(store.GetInt(Keys::kThreeDDepth, -1) == 35);
        SM::SetSetting(store, host, 0, Id::HudDepth, -50, &ev);
        CHECK(store.GetInt(Keys::kHudDepth, -1) == -50);
        SM::SetSetting(store, host, 0, Id::Convergence, 100, &ev);
        CHECK(store.GetInt(Keys::kConvergence, -1) == 100);
        // A row PSXR doesn't show writes nothing.
        keys = Written(store, [&] { SM::SetSetting(store, host, 0, Id::MenuSounds, 1, &ev); });
        CHECK(keys.empty());
        // PSXR next-picture: Background's index is Azahar's BackgroundOptions': without
        // passthrough the second choice is Chroma Key; with it, Passthrough.
        SM::SetSetting(store, host, 0, Id::Background, 1, &ev);
        CHECK(store.GetInt(Keys::kBackground, -1) == Keys::kBackgroundChromaKey);
        SM::HostState pt = host;
        pt.passthrough_ok = true;
        SM::SetSetting(store, pt, 0, Id::Background, 1, &ev);
        CHECK(store.GetInt(Keys::kBackground, -1) == Keys::kBackgroundPassthrough);
        {
            // and Show Controllers greys in passthrough (Azahar's Lock::InPassthrough)
            Menu::MenuModel m;
            SM::BuildModel(store, pt, 0, &m);
            CHECK(m.background == Keys::kBackgroundPassthrough);
            CHECK(m.locked[static_cast<std::size_t>(Id::ShowControllers)] ==
                  Menu::Lock::InPassthrough);
            SM::BuildModel(store, host, 0, &m); // no passthrough offered: not locked for it
            CHECK(m.locked[static_cast<std::size_t>(Id::ShowControllers)] !=
                  Menu::Lock::InPassthrough);
        }
        SM::SetSetting(store, host, 0, Id::Background, 0, &ev);
        CHECK(store.GetInt(Keys::kBackground, -1) == Keys::kBackgroundBlack);
        {
            // Eye-Tracked Convergence and its speed: only where the runtime has eye tracking, the
            // speed only while the switch is on (Azahar's gaze_available).
            Menu::MenuModel m;
            SM::BuildModel(store, host, 0, &m);
            CHECK(!m.gaze_available && !m.eye_tracked_convergence && m.eye_convergence_speed == 25);
            CHECK(!LookEverywhere(m).ids.count(Id::EyeTrackedConvergence));
            SM::HostState eyes = host;
            eyes.gaze_available = true;
            SM::BuildModel(store, eyes, 0, &m);
            Seen seen = LookEverywhere(m);
            CHECK(seen.ids.count(Id::EyeTrackedConvergence) && !seen.ids.count(Id::EyeConvergenceSpeed));
            SM::SetSetting(store, eyes, 0, Id::EyeTrackedConvergence, 1, &ev);
            SM::SetSetting(store, eyes, 0, Id::EyeConvergenceSpeed, 60, &ev);
            CHECK(store.GetBool(Keys::kEyeTrackedConvergence, false));
            CHECK(store.GetInt(Keys::kEyeConvergenceSpeed, -1) == 60);
            SM::BuildModel(store, eyes, 0, &m);
            CHECK(m.eye_tracked_convergence && m.eye_convergence_speed == 60);
            CHECK(LookEverywhere(m).ids.count(Id::EyeConvergenceSpeed));
            SM::SetSetting(store, eyes, 0, Id::EyeTrackedConvergence, 0, &ev);
        }
        {
            // PSXR next-picture: Use All CPU Cores shows only where the session narrowed the CPUs
            Menu::MenuModel m;
            SM::BuildModel(store, host, 0, &m);
            CHECK(!SM::RowShown(m.core, Id::UseAllCpuCores));
            SM::HostState narrowed = host;
            narrowed.cpu_narrowed = true;
            SM::BuildModel(store, narrowed, 0, &m);
            CHECK(SM::RowShown(m.core, Id::UseAllCpuCores) && m.use_all_cpu_cores);
            keys = Written(store, [&] { SM::SetSetting(store, narrowed, 1, Id::UseAllCpuCores, 0, &ev); });
            CHECK(keys == std::vector<std::string>{Keys::kUseAllCpuCores}); // global, in Per-Game too
            CHECK(!store.GetBool(Keys::kUseAllCpuCores, true));
        }
        // Use Global Value: the game's own value goes.
        panel.ClickForTest(host, {Id::Scope, 1});
        panel.ClickForTest(host, {Id::Synthetic3d, 0});
        CHECK(store.GetInt(key, -1) == Keys::kThreeDOff);
        panel.ClickForTest(host, {Id::UseGlobal, static_cast<int>(Id::Synthetic3d)});
        CHECK(store.GetInt(key, -7) == -7);
    }

    // ---- The Main tab's tiles: what each asks the shell ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        const SM::HostState host = HostFor(UI::Console::PS2, true);
        SM::Panel panel(store, 1.0f);
        const auto one = [&](Menu::Target t, SM::Action a, int index = 0) {
            const std::vector<SM::Event> e = panel.ClickForTest(host, t);
            return e.size() == 1 && e[0].action == a && e[0].index == index;
        };
        CHECK(one({Id::QuickSave}, SM::Action::QuickSave));
        CHECK(one({Id::QuickLoad}, SM::Action::QuickLoad));
        CHECK(one({Id::Screenshot}, SM::Action::Screenshot));
        CHECK(one({Id::Restart}, SM::Action::Restart));
        CHECK(one({Id::CloseGame}, SM::Action::CloseGame));
        CHECK(one({Id::Continue}, SM::Action::Continue));
        CHECK(panel.ClickForTest(host, {Id::SaveState}).empty());
        CHECK(panel.View().page == Menu::Page::SaveSlots);
        CHECK(one({Id::Slot, 3}, SM::Action::SaveSlot, 3));
        CHECK(panel.View().page == Menu::Page::Tabs);
        panel.ClickForTest(host, {Id::LoadState});
        CHECK(one({Id::Slot, 3}, SM::Action::LoadSlot, 3));
        panel.ClickForTest(host, {Id::TabButton, static_cast<int>(Menu::Tab::Games)});
        CHECK(panel.View().tab == Menu::Tab::Games);
        // Settings, Console: PS1's and PS2's Analog (PSXR's Window took its Main tile), nothing on PSP.
        CHECK(one({Id::HostConsoleButton}, SM::Action::ConsoleButton));
        SM::HostState held = host; // the game holds the pad's mode: locked, a click does nothing
        held.pad_mode_locked = true;
        CHECK(panel.ClickForTest(held, {Id::HostConsoleButton}).empty());
        CHECK(panel.Model().locked[static_cast<std::size_t>(Id::HostConsoleButton)] != Menu::Lock::None);
        const auto console_rows = [](UI::Console console) {
            Menu::MenuModel m;
            MemorySettingsStore s;
            UI::SetDefaults(s);
            SM::BuildModel(s, HostFor(console, true), 1, &m);
            return Menu::RowIds(Menu::Tab::Settings, m, Menu::SettingsSection::Console);
        };
        CHECK(console_rows(UI::Console::PS2) == std::vector<Id>{Id::HostConsoleButton});
        CHECK(Menu::LabelFor(Id::HostConsoleButton) == "Analog");
        CHECK(console_rows(UI::Console::PS1) == std::vector<Id>{Id::HostConsoleButton});
        CHECK(console_rows(UI::Console::PSP).empty());
        CHECK(Menu::LabelFor(Id::HostConsoleButton).empty());
    }

    // ---- The Controls tab's picture: the game's controller with what presses each button ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        for (const UI::Console console : {UI::Console::PS2, UI::Console::PSP}) {
            const SM::HostState host = HostFor(console, true);
            const Controls::PadPicture pad =
                Controls::GetPadPicture(store, host.profile, host.console, host.game);
            CHECK(pad.shown);
            CHECK(pad.kind == (console == UI::Console::PSP ? UI::PadKind::Psp : UI::PadKind::DualShock));
            CHECK(!pad.labels[UI::PadControl::Cross].empty());
            Menu::MenuModel m;
            SM::BuildModel(store, host, 1, &m);
            CHECK(m.controls_picture_aspect > 0.0f && m.controls_page == 0);
        }
        CHECK(!Controls::GetPadPicture(store, UI::Profile::Frame, UI::Console::None, "").shown);
        Menu::MenuModel m;
        SM::BuildModel(store, HostFor(UI::Console::PS2, false), 1, &m);
        CHECK(m.controls_picture_aspect == 0.0f);
    }

    // ---- PSXR next-scale: World Scale (Settings, Immersive): Azahar's 33 stops, per game, locked
    // with PSXR's reasons until Immersive Mode is on in a game that has it; PSXR's Immersive Mode On
    // counts as Azahar's Full modes ----
    {
        CHECK(Menu::HostFullModeFrom() == 1);
        MemorySettingsStore store;
        UI::SetDefaults(store);
        SM::HostState host = HostFor(UI::Console::PS1, true);
        const auto lock = [&](int scope) {
            Menu::MenuModel m;
            SM::BuildModel(store, host, scope, &m);
            return m.locked[static_cast<std::size_t>(Id::WorldScale)];
        };
        const auto host_lock = [](UI::Lock l) {
            return static_cast<Menu::Lock>(Menu::kHostLock + static_cast<uint8_t>(l));
        };
        CHECK(lock(1) == host_lock(UI::Lock::NoImmersive));
        host.three_d.immersive = host.three_d.immersive_ok = true;
        host.three_d.world_scale = false;
        CHECK(lock(1) == host_lock(UI::Lock::NoWorldScale));
        host.three_d.world_scale = true;
        CHECK(lock(1) == host_lock(UI::Lock::ImmersiveOff));
        std::vector<SM::Event> ev;
        // Aspect Ratio: the menu's items are VR/aspect_ratio's values, in order
        CHECK(Menu::HostScreenShapes(SM::CapsFor(host.console)) ==
              (std::vector<std::string>{"Automatic", "Standard (4:3)", "Widescreen (16:9)"}));
        for (const int shape : {1, 2, 0}) {
            SM::SetSetting(store, host, 1, Id::ScreenShape, shape, &ev);
            CHECK(IntFor(store, host.game, Keys::kAspectRatio, -1) == shape);
        }
        SM::SetSetting(store, host, 1, Id::ImmersiveMode, 1, &ev);
        CHECK(lock(1) == Menu::Lock::None);
        Menu::MenuModel m;
        SM::BuildModel(store, host, 1, &m);
        CHECK(m.world_scale_stop == 20); // 100%
        const auto ids = Menu::RowIds(Menu::Tab::Settings, m, Menu::SettingsSection::Immersive);
        CHECK(std::find(ids.begin(), ids.end(), Id::WorldScale) != ids.end());
        const std::string key = UI::PerGameKey(Keys::kWorldScale, host.game);
        const auto keys = Written(store, [&] { SM::SetSetting(store, host, 1, Id::WorldScale, 26, &ev); });
        CHECK(keys == std::vector<std::string>{key});
        CHECK(store.GetDouble(key, 0.0) == 200.0 && store.GetDouble(Keys::kWorldScale, 0.0) == 100.0);
        store.Set(key, 87.25); // a grip's value: the slider shows the nearest stop
        SM::BuildModel(store, host, 1, &m);
        CHECK(m.world_scale_stop == 19); // 90%
        SM::SetSetting(store, host, 0, Id::WorldScale, 14, &ev); // Global: 50%
        CHECK(store.GetDouble(Keys::kWorldScale, 0.0) == 50.0 && store.GetDouble(key, 0.0) == 87.25);
    }

    // ---- PSXR n-immersive: Camera Pullback and HUD Spacing (Settings, Immersive): Azahar's sliders,
    // locked until Immersive Mode is on, per game or global, gone where the core hasn't the option ----
    for (const UI::Console console : {UI::Console::PS1, UI::Console::PS2, UI::Console::PSP}) {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        SM::HostState host = HostFor(console, true);
        host.three_d.immersive = host.three_d.immersive_ok = true;
        Menu::MenuModel m;
        const auto ids = [&] {
            SM::BuildModel(store, host, 1, &m);
            return Menu::RowIds(Menu::Tab::Settings, m, Menu::SettingsSection::Immersive);
        };
        const Id rows[] = {Id::CameraPullback, Id::HudSpacingX, Id::HudSpacingY};
        const char* keys[] = {Keys::kCameraPullback, Keys::kHudSpacingX, Keys::kHudSpacingY};
        std::vector<Id> now = ids();
        for (const Id id : rows) {
            CHECK(std::count(now.begin(), now.end(), id) == 1);
            CHECK(m.locked[static_cast<std::size_t>(id)] ==
                  static_cast<Menu::Lock>(Menu::kHostLock + static_cast<uint8_t>(UI::Lock::ImmersiveOff)));
            CHECK(Menu::PerGameSetting(id));
        }
        std::vector<SM::Event> ev;
        SM::SetSetting(store, host, 1, Id::ImmersiveMode, 1, &ev);
        ids();
        CHECK(m.camera_pullback == 0 && m.hud_spacing_x == 100 && m.hud_spacing_y == 100);
        const int values[] = {300, 0, 150};
        for (int i = 0; i < 3; i++) {
            CHECK(m.locked[static_cast<std::size_t>(rows[i])] == Menu::Lock::None);
            const std::string own = UI::PerGameKey(keys[i], host.game);
            const auto wrote = Written(store, [&] { SM::SetSetting(store, host, 1, rows[i], values[i], &ev); });
            CHECK(wrote == std::vector<std::string>{own});
            CHECK(store.GetDouble(own, -1.0) == values[i]);
        }
        ids();
        CHECK(m.camera_pullback == 300 && m.hud_spacing_x == 0 && m.hud_spacing_y == 150);
        // Horizontal and Vertical Scale: where the core's picture is a window of the game's own.
        {
            const Id scales[] = {Id::ScaleX, Id::ScaleY};
            const char* scale_keys[] = {Keys::kImmersiveScaleX, Keys::kImmersiveScaleY};
            const int put[] = {-35, 100};
            for (int i = 0; i < 2; i++) {
                now = ids();
                CHECK(std::count(now.begin(), now.end(), scales[i]) == 1);
                CHECK(m.locked[static_cast<std::size_t>(scales[i])] == Menu::Lock::None);
                const std::string own = UI::PerGameKey(scale_keys[i], host.game);
                const auto wrote = Written(store, [&] { SM::SetSetting(store, host, 1, scales[i], put[i], &ev); });
                CHECK(wrote == std::vector<std::string>{own});
            }
            ids();
            CHECK(m.scale_x == -35 && m.scale_y == 100);
            // Fill View, and the Position tab's Immersive Offset.
            const auto position = [&] {
                SM::BuildModel(store, host, 1, &m);
                return Menu::RowIds(Menu::Tab::Position, m, Menu::SettingsSection::Immersive);
            };
            CHECK(std::count(now.begin(), now.end(), Id::FillView) == 1);
            CHECK(m.locked[static_cast<std::size_t>(Id::FillView)] == Menu::Lock::None);
            now = position();
            CHECK(std::count(now.begin(), now.end(), Id::ImmersiveOffset) == 1);
            CHECK(m.immersive_offset == "None" && !m.immersive_offset_set);
            store.Set(Keys::kImmersiveOffsetX, -2.5);
            position();
            CHECK(m.immersive_offset == "Left 2.5\u00b0" && m.immersive_offset_set);
            // 3D Depth: Immersive's own while it is on, the screen's own while it isn't.
            {
                const auto depth = [&](int v) {
                    return Written(store, [&] { SM::SetSetting(store, host, 1, Id::Depth3d, v, &ev); });
                };
                CHECK(depth(70) == std::vector<std::string>{UI::PerGameKey(Keys::kImmersiveDepth, host.game)});
                ids();
                CHECK(m.depth_3d == 70);
                SM::SetSetting(store, host, 1, Id::ImmersiveMode, 0, &ev);
                CHECK(depth(30) == std::vector<std::string>{UI::PerGameKey(Keys::kThreeDDepth, host.game)});
                ids();
                CHECK(m.depth_3d == 30);
                CHECK(m.locked[static_cast<std::size_t>(Id::FillView)] ==
                      static_cast<Menu::Lock>(Menu::kHostLock + static_cast<uint8_t>(UI::Lock::ImmersiveOff)));
                SM::SetSetting(store, host, 1, Id::ImmersiveMode, 1, &ev);
            }
            host.three_d.immersive_window_sizes = false; // a PS2 game whose profile can't
            ids();
            CHECK(m.locked[static_cast<std::size_t>(Id::ScaleX)] ==
                  static_cast<Menu::Lock>(Menu::kHostLock + static_cast<uint8_t>(UI::Lock::NoWindowSize)));
            host.three_d.immersive_window = false; // PS1, PSP
            now = ids();
            CHECK(std::count(now.begin(), now.end(), Id::ScaleX) == 0 && std::count(now.begin(), now.end(), Id::ScaleY) == 0);
            CHECK(std::count(now.begin(), now.end(), Id::FillView) == 0);
            now = position();
            CHECK(std::count(now.begin(), now.end(), Id::ImmersiveOffset) == 0);
        }
        host.three_d.camera_pullback = host.three_d.hud_spacing = false; // a core without them
        now = ids();
        for (const Id id : rows) {
            CHECK(std::count(now.begin(), now.end(), id) == 0);
        }
    }

    // ---- Edge Fill has no Overscan: three choices, each writes its own value and comes back; and
    // Shader in Diorama writes its key ----
    {
        MemorySettingsStore store;
        UI::SetDefaults(store);
        SM::HostState host = HostFor(UI::Console::PS1, true);
        std::vector<SM::Event> ev;
        Menu::MenuModel m;
        SM::BuildModel(store, host, 0, &m);
        const std::vector<std::string> edges = Menu::HostEdgeFills(m.core);
        CHECK((edges == std::vector<std::string>{"Stretch", "Crop", "Black"}));
        CHECK(m.depth_edges == 2); // Black
        const int stored[3] = {0, 1, 3};
        const char* tips[3] = {"Repeats the edge.", "Trims both sides.", "Leaves it black."};
        for (int i = 0; i < 3; i++) {
            SM::SetSetting(store, host, 0, Id::DepthEdges, i, &ev);
            CHECK(store.GetInt(Keys::kEdgeFill, -1) == stored[i]);
            SM::BuildModel(store, host, 0, &m);
            CHECK(m.depth_edges == i);
            CHECK(Menu::HostExplainOption(Id::DepthEdges, i, m.core) == tips[i]);
        }
        CHECK(m.diorama_shader);
        store.Set(Keys::kShader, int64_t{5}); // else locked or not shown
        store.Set(Keys::kThreeDDepth, 100.0);
        SM::SetSetting(store, host, 0, Id::DioramaShader, 0, &ev);
        CHECK(!store.GetBool(Keys::kDioramaShader, true));
        SM::BuildModel(store, host, 0, &m);
        CHECK(!m.diorama_shader);
        CHECK(Menu::HostDrawsCustomInLayers());
    }

    // ---- The table: one entry per row, each with its reader and proof ----
    {
        std::set<Id> ids;
        for (const SM::RowEntry& r : SM::Rows()) {
            CHECK(ids.insert(r.id).second);
            CHECK(r.reader && *r.reader && r.proof && *r.proof);
        }
        CHECK(!SM::LeftOutRows().empty());
    }

    // ---- Every id of tab_menu.h is a table row, drawn and handled elsewhere, left out with its
    // reason, or another console's: once, never none (a new Azahar id fails here until it is
    // placed). What is left out or another console's never shows on PS1, PS2 or PSP. ----
    {
        std::vector<int> bucket(static_cast<std::size_t>(Menu::kIdCount), 0);
        std::vector<std::string> where(static_cast<std::size_t>(Menu::kIdCount));
        const auto put = [&](Id id, const char* list) {
            const auto i = static_cast<std::size_t>(id);
            if (i >= bucket.size()) {
                CHECK(!"an id past Id::Count");
                return;
            }
            bucket[i]++;
            where[i] += where[i].empty() ? list : std::string(", ") + list;
        };
        for (const SM::RowEntry& r : SM::Rows()) {
            put(r.id, "Rows");
        }
        for (const SM::OtherPlace& o : SM::OtherPlaces()) {
            put(o.id, "OtherPlaces");
            CHECK(o.where && *o.where);
        }
        std::set<Id> hidden;
        for (const SM::LeftOut& l : SM::LeftOutRows()) {
            CHECK(l.row && *l.row && l.why && *l.why);
            for (const Id id : l.ids) {
                put(id, "LeftOutRows");
                hidden.insert(id);
            }
        }
        for (const Id id : SM::OtherConsoles()) {
            put(id, "OtherConsoles");
            hidden.insert(id);
        }
        int unplaced = 0;
        for (int i = 0; i < Menu::kIdCount; i++) {
            const auto n = static_cast<std::size_t>(i);
            if (bucket[n] != 1) {
                unplaced++;
                std::printf("id %d (\"%s\"): %s\n", i, Menu::LabelFor(static_cast<Id>(i)).c_str(),
                            bucket[n] == 0 ? "in no list: add it to Rows, OtherPlaces, LeftOutRows "
                                             "or OtherConsoles (menu_rows.cpp)"
                                           : ("in " + where[n]).c_str());
            }
        }
        CHECK(unplaced == 0);
        for (const UI::Console console : {UI::Console::PS1, UI::Console::PS2, UI::Console::PSP}) {
            for (const bool playing : {false, true}) {
                MemorySettingsStore store;
                UI::SetDefaults(store);
                Menu::MenuModel m;
                SM::BuildModel(store, HostFor(console, playing), 1, &m);
                for (const Id id : hidden) {
                    if (SM::RowShown(m.core, id)) {
                        std::printf("id %d (\"%s\") is listed as not in PSXR, but shows\n",
                                    static_cast<int>(id), Menu::LabelFor(id).c_str());
                        CHECK(!SM::RowShown(m.core, id));
                    }
                }
            }
        }
    }

    std::printf("shared_menu_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
