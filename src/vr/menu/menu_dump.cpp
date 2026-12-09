// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: after Azahar VR's src/frame_xr/menu/menu_dump.cpp (sr-fix 4d7449145) and the checks of its
// menu sweep (46c7a78ba: every page opens, fits, and the pad reaches every control).

// Draws every tab and page of the VR menu with the real menu code into PNG files, with sample
// values, and checks each one:
//  - text: no line is drawn past its list's clip or the panel, no row's label runs into its
//    control, no segment's label is cut, no game title is cut;
//  - tooltips: every control of a settings row has one (app-ui-rules: explanations live there);
//  - the pad: from the rail, D-Pad steps (VrMenu::Next's rule) reach every control that does
//    something.
//
//   psxr-menu-dump OUT_DIR [--px-per-dp N] [--only PREFIX]
//
// Exit code 1 when a check failed (each failure is printed).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "vr/menu/games_tab.h"
#include "vr/menu/md3.h"
#include "vr/menu/vr_menu.h"
#include "vr/settings_keys.h"
#include "vr/ui/png_write.h"

#ifdef PSXR_HAVE_PADART
#include "vr/padart/pad_art.h"
#endif

using namespace PSXR::VR::UI;
using namespace FrameXr::Menu;
using Kind = MenuWidget::Kind;

namespace {

int g_failures = 0;

void Fail(const std::string& shot, const std::string& what) {
    std::printf("FAIL %s: %s\n", shot.c_str(), what.c_str());
    g_failures++;
}

GamesList SampleGames() {
    auto list = std::make_shared<GamesSnapshot>();
    struct G {
        const char* title;
        GameSystem system;
        bool favourite;
    };
    const G games[] = {
        {"Dragon Quest VIII: Journey of the Cursed King", GameSystem::PS2, true},
        {"Crash Bandicoot", GameSystem::PS1, false},
        {"Final Fantasy III", GameSystem::PSP, false},
        {"Shadow of the Colossus", GameSystem::PS2, false},
        {"Spyro the Dragon", GameSystem::PS1, true},
        {"Ratchet & Clank", GameSystem::PS2, false},
        {"Patapon", GameSystem::PSP, false},
        {"Ape Escape", GameSystem::PS1, false},
        {"Okami", GameSystem::PS2, false},
        {"Metal Gear Solid", GameSystem::PS1, false},
        {"Jak and Daxter: The Precursor Legacy", GameSystem::PS2, false},
        {"LocoRoco", GameSystem::PSP, false},
    };
    int i = 0;
    for (const G& g : games) {
        GameEntry e;
        e.path = std::string("/games/") + g.title;
        e.title = g.title;
        e.file_name = g.title;
        e.system = g.system;
        e.favorite = g.favourite;
        e.played_s = static_cast<uint64_t>(3600 * (12 - i));
        list->games.push_back(std::move(e));
        i++;
    }
    return list;
}

MenuState BaseState() {
    MenuState s;
    s.title = "Dragon Quest VIII: Journey of the Cursed King";
    s.settings.has_game = true;
    s.settings.console = Console::PS2;
    s.settings.profile = Profile::Frame;
    s.settings.passthrough_ok = true;
    s.settings.can_curve = true;
    for (const SettingRow& row : GetSettingRows()) {
        s.settings.values.global[static_cast<size_t>(row.id)] = row.default_value;
        s.settings.values.game[static_cast<size_t>(row.id)] = row.default_value;
    }
    s.saves.has_quick_save = true;
    s.saves.slots[0] = "2026-12-08 21:14";
    s.saves.slots[2] = "2026-12-07 18:02";
    s.games.list = SampleGames();
    s.games.running = "/games/Dragon Quest VIII: Journey of the Cursed King";
    s.games.UpdateShown();
    s.edit.pad_name = "DualShock 2";
    return s;
}

bool Actionable(const MenuWidget& w) {
    return w.item != MenuItem::None && !w.disabled && w.kind != Kind::Option &&
           w.kind != Kind::Menu && w.kind != Kind::Popup && w.kind != Kind::Scrollbar &&
           w.kind != Kind::GameOptions;
}

// VrMenu::Next's rule over every control that does something.
const MenuWidget* Step(const std::vector<const MenuWidget*>& all, const MenuWidget& from, int dx,
                       int dy) {
    const float x = from.rect.Cx(), y = from.rect.Cy();
    const MenuWidget* best = nullptr;
    float best_cost = 0.0f;
    for (const MenuWidget* w : all) {
        const float along = dx != 0 ? (w->rect.Cx() - x) * static_cast<float>(dx)
                                    : (w->rect.Cy() - y) * static_cast<float>(dy);
        if (along < 4.0f) {
            continue;
        }
        const float aside = dx != 0 ? std::max({w->rect.y0 - y, y - w->rect.y1, 0.0f})
                                    : std::max({w->rect.x0 - x, x - w->rect.x1, 0.0f});
        const float cost = along + aside * 4.0f;
        if (!best || cost < best_cost) {
            best = w;
            best_cost = cost;
        }
    }
    return best;
}

std::string Name(const MenuWidget& w) {
    std::string n = w.label.empty() ? w.value : w.label;
    if (n.empty()) {
        n = "item " + std::to_string(static_cast<int>(w.item)) + "/" + std::to_string(w.index);
    }
    return n;
}

void CheckReach(const std::string& shot, const std::vector<MenuWidget>& widgets) {
    std::vector<const MenuWidget*> all;
    for (const MenuWidget& w : widgets) {
        if (Actionable(w) && (!w.clipped || w.clip.Contains(w.rect.Cx(), w.rect.Cy()))) {
            all.push_back(&w);
        }
    }
    if (all.empty()) {
        return;
    }
    // A popup has the pad to itself.
    const bool popup = std::any_of(widgets.begin(), widgets.end(), [](const MenuWidget& w) {
        return w.item == MenuItem::PopupOption;
    });
    if (popup) {
        std::erase_if(all, [](const MenuWidget* w) { return w->item != MenuItem::PopupOption; });
    }
    std::set<const MenuWidget*> seen{all.front()};
    std::vector<const MenuWidget*> todo{all.front()};
    while (!todo.empty()) {
        const MenuWidget* w = todo.back();
        todo.pop_back();
        for (const auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
            const MenuWidget* n = Step(all, *w, dx, dy);
            if (n && seen.insert(n).second) {
                todo.push_back(n);
            }
        }
    }
    for (const MenuWidget* w : all) {
        if (!seen.count(w)) {
            Fail(shot, "the pad can't reach \"" + Name(*w) + "\"");
        }
    }
}

void CheckLayout(const std::string& shot, const Kit& kit, const std::vector<MenuWidget>& widgets) {
    constexpr float kSegPad = 24.0f; // md3.cpp (the selected one's check is left out where it
                                     // doesn't fit, as md3 draws it)
    constexpr float kLeft = 104.0f + 24.0f;             // vr_menu.cpp LEFT
    for (const MenuWidget& w : widgets) {
        if (w.kind == Kind::Segmented) {
            const std::vector<float> edges = kit.SegmentEdges(w.control, w.options);
            for (size_t i = 0; i < w.options.size(); i++) {
                const float room = edges[i + 1] - edges[i] - kSegPad + 0.5f;
                if (kit.TextWidth(Type::Label, w.options[i]) > room) {
                    Fail(shot, "segment \"" + w.options[i] + "\" of \"" + Name(w) + "\" is cut");
                }
            }
        }
        const bool row = w.item == MenuItem::Setting &&
                         (w.kind == Kind::Segmented || w.kind == Kind::Switch ||
                          w.kind == Kind::Slider || w.kind == Kind::Dropdown);
        if (row && !w.label.empty() &&
            kLeft + kit.TextWidth(Type::Body, w.label) + 8.0f > w.control.x0) {
            Fail(shot, "the label \"" + w.label + "\" runs into its control");
        }
        if (row && w.tooltip.empty()) {
            Fail(shot, "\"" + w.label + "\" has no tooltip");
        }
    }
}

void CheckText(const std::string& shot, const std::vector<DrawnText>& drawn) {
    for (const DrawnText& t : drawn) {
        const Rect& b = t.box;
        const Rect& c = t.clip;
        const bool clipped = c.x0 > -1e8f;
        // A line partly in a scrolled list is fine; one drawn across the clip's edge is cut.
        if (clipped && b.y1 > c.y0 && b.y0 < c.y1 && (b.y0 < c.y0 - 0.5f || b.y1 > c.y1 + 0.5f)) {
            continue; // scrolled half out: the list draws it so
        }
        if (b.x0 < -0.5f || b.x1 > VrMenu::WIDTH + 0.5f || b.y0 < -0.5f ||
            b.y1 > VrMenu::HEIGHT + 0.5f) {
            Fail(shot, "\"" + t.text + "\" is drawn past the panel");
        }
        if (clipped && b.y1 > c.y0 && b.y0 < c.y1 && (b.x0 < c.x0 - 0.5f || b.x1 > c.x1 + 0.5f)) {
            Fail(shot, "\"" + t.text + "\" is wider than its list");
        }
    }
}

// Until PadArt has its drawings: the area the pad takes, named.
void DrawPadSlot(Kit* kit, Canvas* canvas, const Rect& area, const MenuState& state, int lit) {
#ifdef PSXR_HAVE_PADART
    const PadKind kind = state.settings.console == Console::PSP ? PadKind::Psp : PadKind::DualShock;
    const PadProfile profile =
        state.settings.profile == Profile::Quest ? PadProfile::Quest : PadProfile::Frame;
    DrawPad(kit, canvas, area, kind, DefaultPadLabels(kind, profile), lit);
#else
    (void)canvas;
    (void)lit;
    kit->Stroke(area, 16.0f, 1.0f, Tok::kOutlineVariant);
    kit->TextMid(area.Cx(), area.Cy(), Type::Body, Tok::kOnSurfaceVariant,
                 state.settings.console == Console::PSP ? "PSP" : "DualShock", 1);
#endif
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s OUT_DIR [--px-per-dp N] [--only PREFIX]\n", argv[0]);
        return 2;
    }
    const std::string out = argv[1];
    float px_per_dp = 1.5f;
    std::string only;
    for (int i = 2; i + 1 < argc; i += 2) {
        const std::string a = argv[i];
        if (a == "--px-per-dp") {
            px_per_dp = static_cast<float>(std::atof(argv[i + 1]));
        } else if (a == "--only") {
            only = argv[i + 1];
        }
    }
    std::filesystem::create_directories(out);

    Kit kit(px_per_dp);
    Canvas canvas;
    canvas.Init(static_cast<int>(std::lround(VrMenu::WIDTH * px_per_dp)),
                static_cast<int>(std::lround(VrMenu::HEIGHT * px_per_dp)));
    VrMenu::DrawExtras extras;
    extras.draw_pad = DrawPadSlot;

    struct Shot {
        std::string name;
        std::function<void(MenuState&)> set;
    };
    const auto hover = [](MenuState& s, MenuItem item, int index) {
        s.hover = item;
        s.hover_index = index;
        s.show_tooltip = true;
    };
    const std::vector<Shot> shots = {
        {"main", [](MenuState&) {}},
        {"main-ps1", [](MenuState& s) {
             s.settings.console = Console::PS1;
             s.title = "Crash Bandicoot";
             s.analog = true;
         }},
        {"main-psp", [](MenuState& s) {
             s.settings.console = Console::PSP;
             s.title = "Final Fantasy III";
         }},
        {"main-save", [](MenuState& s) { s.page = MenuPage::Save; }},
        {"main-load", [](MenuState& s) { s.page = MenuPage::Load; }},
        {"games", [](MenuState& s) { s.tab = MenuTab::Games; }},
        {"games-ps1", [](MenuState& s) {
             s.tab = MenuTab::Games;
             s.games.chip = SystemFilter::PS1;
             s.games.UpdateShown();
         }},
        {"games-search", [](MenuState& s) {
             s.tab = MenuTab::Games;
             s.games.typing = true;
             s.games.Type('c');
             s.games.Type('r');
         }},
        {"games-options", [](MenuState& s) {
             s.tab = MenuTab::Games;
             s.games.popup = MenuGames::Popup::Options;
             s.games.game = "/games/Crash Bandicoot";
         }},
        {"games-question", [](MenuState& s) {
             s.tab = MenuTab::Games;
             s.games.popup = MenuGames::Popup::Question;
             s.games.game = "/games/Crash Bandicoot";
             s.games.loses_progress = true;
         }},
        {"position", [](MenuState& s) { s.tab = MenuTab::Position; }},
        {"position-per-game", [&](MenuState& s) {
             s.tab = MenuTab::Position;
             s.settings.scope = Scope::PerGame;
             s.settings.Set(SettingId::ScreenCurve, 30);
             s.settings.Set(SettingId::Distance, 2.5);
             hover(s, MenuItem::Scope, 0);
         }},
        {"position-tooltip", [&](MenuState& s) {
             s.tab = MenuTab::Position;
             hover(s, MenuItem::Setting, static_cast<int>(SettingId::AspectRatio));
         }},
        {"controls", [](MenuState& s) { s.tab = MenuTab::Controls; }},
        {"controls-ps1", [](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.settings.console = Console::PS1;
         }},
        {"controls-psp", [](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.settings.console = Console::PSP;
         }},
        {"controls-quest", [](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.settings.profile = Profile::Quest;
         }},
        {"controls-buttons", [](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.controls_page = CONTROLS_BUTTONS;
         }},
        {"controls-buttons-quest", [&](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.controls_page = CONTROLS_BUTTONS;
             s.settings.profile = Profile::Quest;
             hover(s, MenuItem::Setting, static_cast<int>(SettingId::FaceButtons));
         }},
        {"controls-buttons-psp-quest", [](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.controls_page = CONTROLS_BUTTONS;
             s.settings.profile = Profile::Quest;
             s.settings.console = Console::PSP;
         }},
        {"controls-shortcuts", [](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.controls_page = CONTROLS_SHORTCUTS;
         }},
        {"controls-shortcuts-quest", [](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.controls_page = CONTROLS_SHORTCUTS;
             s.settings.profile = Profile::Quest;
         }},
        {"controls-edit", [](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.page = MenuPage::EditControls;
             // Sample chips until the controls editor makes them (PadArt's placement).
             const char* names[][2] = {{"Cross", "A"},     {"Circle", "B"}, {"Square", "X"},
                                       {"Triangle", "Y"},  {"L1", "Left Bumper"},
                                       {"R1", "Right Bumper"}, {"L2", "Left Trigger"},
                                       {"R2", "Right Trigger"}};
             for (int i = 0; i < 8; i++) {
                 const float x = i < 4 ? 664.0f : 136.0f;
                 const float y = 128.0f + static_cast<float>(i % 4) * 64.0f;
                 s.edit.chips.push_back(
                     {names[i][0], names[i][1], {x, y, x + 136.0f, y + 40.0f}, 0, 0});
             }
         }},
        {"controls-edit-listening", [](MenuState& s) {
             s.tab = MenuTab::Controls;
             s.page = MenuPage::EditControls;
             s.edit.chips.push_back({"Cross", "A", {664, 128, 800, 168}, 0, 0});
             s.edit.chips.push_back({"Circle", "B", {664, 192, 800, 232}, 0, 0});
             s.edit.listening = 0;
             s.edit.prompt = "Press a Button";
         }},
        {"settings", [](MenuState& s) { s.tab = MenuTab::Settings; }},
        {"settings-display", [](MenuState& s) {
             s.tab = MenuTab::Settings;
             s.section = MenuSection::Display;
         }},
        {"settings-display-chroma", [](MenuState& s) {
             s.tab = MenuTab::Settings;
             s.section = MenuSection::Display;
             s.settings.Set(SettingId::Background, PSXR::VR::Keys::kBackgroundChromaKey);
         }},
        {"settings-display-no-passthrough", [](MenuState& s) {
             s.tab = MenuTab::Settings;
             s.section = MenuSection::Display;
             s.settings.passthrough_ok = false;
         }},
        {"settings-per-game", [&](MenuState& s) {
             s.tab = MenuTab::Settings;
             s.settings.scope = Scope::PerGame;
             hover(s, MenuItem::Setting, static_cast<int>(SettingId::MenuPausesGame));
         }},
        {"settings-no-game", [](MenuState& s) {
             s.tab = MenuTab::Settings;
             s.section = MenuSection::Display;
             s.settings.has_game = false;
             s.title.clear();
         }},
    };

    int written = 0;
    for (const Shot& shot : shots) {
        if (!only.empty() && shot.name.rfind(only, 0) != 0) {
            continue;
        }
        MenuState state = BaseState();
        shot.set(state);
        std::vector<DrawnText> drawn;
        kit.RecordText(&drawn);
        VrMenu::GamesDraw games;
        VrMenu::Draw(&kit, &canvas, state, [](const std::string&) { return nullptr; }, &games,
                     &extras);
        kit.RecordText(nullptr);
        const std::vector<MenuWidget> widgets = VrMenu::Layout(state);
        CheckText(shot.name, drawn);
        CheckLayout(shot.name, kit, widgets);
        CheckReach(shot.name, widgets);
        for (const auto& [index, over] : games.cut_titles) {
            Fail(shot.name, "a game title is cut (" + std::to_string(over) + " dp)");
        }
        const std::string path = out + "/menu-" + shot.name + ".png";
        if (!PSXR::VR::Png::Write(path, canvas, true)) {
            Fail(shot.name, "can't write " + path);
            continue;
        }
        std::printf("%s\n", path.c_str());
        written++;
    }
    std::printf("%d pictures, %d failed checks\n", written, g_failures);
    return g_failures == 0 ? 0 : 1;
}
