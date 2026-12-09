// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// MenuController and the settings table: pad and beam presses, values in the store, scopes.

#include <cstdio>
#include <string>

#include "vr/menu/menu_controller.h"
#include "vr/settings_keys.h"

using namespace PSXR::VR;
using namespace PSXR::VR::UI;

namespace {
int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                                  \
    do {                                                                                          \
        g_checks++;                                                                               \
        if (!(c)) {                                                                               \
            g_failed++;                                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                              \
        }                                                                                         \
    } while (0)

MenuContext Context() {
    MenuContext c;
    c.game = "SLUS-20946";
    c.title = "Dragon Quest VIII";
    c.console = Console::PS2;
    c.profile = Profile::Frame;
    c.passthrough_ok = true;
    return c;
}

bool Has(const std::vector<MenuEvent>& events, MenuAction action, int index = -1) {
    for (const MenuEvent& e : events) {
        if (e.action == action && (index < 0 || e.index == index)) {
            return true;
        }
    }
    return false;
}

const MenuWidget* Find(const std::vector<MenuWidget>& widgets, MenuItem item, int index = -1) {
    for (const MenuWidget& w : widgets) {
        if (w.item == item && (index < 0 || w.index == index)) {
            return &w;
        }
    }
    return nullptr;
}

// Beam press and release in the middle of a widget (or at `x`).
std::vector<MenuEvent> Click(MenuController& m, MenuItem item, int index = -1, float x = -1) {
    const std::vector<MenuWidget> widgets = VrMenu::Layout(m.State());
    const MenuWidget* w = Find(widgets, item, index);
    if (!w) {
        std::printf("no widget %d/%d\n", static_cast<int>(item), index);
        g_failed++;
        return {};
    }
    const float px = x >= 0 ? x : w->rect.Cx();
    m.Pointer(px, w->rect.Cy(), true);
    return m.Pointer(px, w->rect.Cy(), false);
}

void Defaults() {
    MemorySettingsStore store;
    SetDefaults(store);
    CHECK(store.GetDouble(Keys::kScreenDistance, 0) == Keys::kScreenDistanceDefault);
    CHECK(store.GetBool(Keys::kMenuPausesGame, false) == true);
    CHECK(store.GetInt(Keys::kBackground, -1) == Keys::kBackgroundBlack);
    // Every row has a key, a label and a tooltip; keys are unique.
    for (const SettingRow& a : GetSettingRows()) {
        if (a.kind == RowKind::Header) {
            CHECK(!a.label.empty()); // PSXR host3d: Stereoscopic 3D, no value of its own
            continue;
        }
        // PSXR frame gen: Import Lossless.dll is an action; it stores nothing, so has no key.
        CHECK((!a.key.empty() || a.id == SettingId::ImportLosslessDll) && !a.label.empty() &&
              !a.tooltip.empty());
        for (const SettingRow& b : GetSettingRows()) {
            // PSXR diorama: Dominant Eye's one key has two places (never shown together).
            const bool dominant = (a.id == SettingId::DominantEye &&
                                   b.id == SettingId::LayerDominantEye) ||
                                  (a.id == SettingId::LayerDominantEye &&
                                   b.id == SettingId::DominantEye);
            CHECK(&a == &b || a.key != b.key || a.key.empty() || dominant); // empty: Import, a header
        }
    }
}

void TabsWithBumpers() {
    MemorySettingsStore store;
    SetDefaults(store);
    MenuController m(store);
    m.Open(Context());
    CHECK(m.State().tab == MenuTab::Main);
    const MenuTab order[] = {MenuTab::Games, MenuTab::Position, MenuTab::Controls,
                             MenuTab::Settings, MenuTab::Main};
    for (MenuTab tab : order) {
        m.Pad({0, 0, false, false, 1});
        CHECK(m.State().tab == tab);
    }
    m.Pad({0, 0, false, false, -1});
    CHECK(m.State().tab == MenuTab::Settings);
}

void MainActions() {
    MemorySettingsStore store;
    SetDefaults(store);
    MenuController m(store);
    m.Open(Context());
    CHECK(Has(Click(m, MenuItem::Resume), MenuAction::Close));
    const auto save = Click(m, MenuItem::QuickSave);
    CHECK(Has(save, MenuAction::QuickSave) && Has(save, MenuAction::Close));
    CHECK(!Find(VrMenu::Layout(m.State()), MenuItem::QuickLoad) ||
          Find(VrMenu::Layout(m.State()), MenuItem::QuickLoad)->disabled); // no quick save yet
    m.MutableState().saves.has_quick_save = true;
    CHECK(Has(Click(m, MenuItem::QuickLoad), MenuAction::QuickLoad));
    Click(m, MenuItem::SaveState);
    CHECK(m.State().page == MenuPage::Save);
    CHECK(Has(Click(m, MenuItem::Slot, 3), MenuAction::SaveSlot, 3));
    m.Open(Context()); // the host closed it; it opens on Main
    CHECK(m.State().page == MenuPage::Main);
    Click(m, MenuItem::LoadState);
    m.Pad({0, 0, false, true, 0}); // B: back to Main
    CHECK(m.State().page == MenuPage::Main);
    CHECK(Has(m.Pad({0, 0, false, true, 0}), MenuAction::Close)); // B on Main closes
    CHECK(Has(Click(m, MenuItem::Analog), MenuAction::Analog));
}

void SettingsGoToTheStore() {
    MemorySettingsStore store;
    SetDefaults(store);
    MenuController m(store);
    m.Open(Context());
    m.GoTo(MenuTab::Position);
    // A slider by the pad: Distance one step up.
    MenuState& s = m.MutableState();
    s.hover = MenuItem::Setting;
    s.hover_index = static_cast<int>(SettingId::Distance);
    const auto events = m.Pad({1, 0, false, false, 0});
    CHECK(Has(events, MenuAction::SettingChanged, static_cast<int>(SettingId::Distance)));
    CHECK(std::abs(store.GetDouble(Keys::kScreenDistance, 0) - 2.1) < 1e-9);
    // Screen Curve's stops: 15 degrees, then 30.
    s.hover_index = static_cast<int>(SettingId::ScreenCurve);
    m.Pad({1, 0, false, false, 0});
    m.Pad({1, 0, false, false, 0});
    CHECK(store.GetInt(Keys::kScreenCurve, -1) == 30);

    // Per-Game: the game's own value; the global one stays.
    {
        const std::vector<MenuWidget> widgets = VrMenu::Layout(m.State());
        const MenuWidget* scope = Find(widgets, MenuItem::Scope);
        CHECK(scope != nullptr);
        if (scope) {
            Click(m, MenuItem::Scope, -1, scope->control.x0 + scope->control.W() * 0.75f);
        }
    }
    CHECK(s.settings.scope == Scope::PerGame);
    s.hover = MenuItem::Setting;
    s.hover_index = static_cast<int>(SettingId::ScreenCurve);
    m.Pad({1, 0, false, false, 0});
    CHECK(store.GetInt(Keys::kScreenCurve, -1) == 30);
    CHECK(store.GetInt(PerGameKey(Keys::kScreenCurve, "SLUS-20946"), -1) == 45);
    CHECK(m.State().settings.Get(SettingId::ScreenCurve) == 45);
    CHECK(CountOwnValues(MenuSection::Screen, m.State().settings) == 1);
    // Use Global Values for All.
    Click(m, MenuItem::ScopeMore);
    CHECK(m.State().open_scope);
    Click(m, MenuItem::PopupOption, 0);
    CHECK(!store.GetInt(PerGameKey(Keys::kScreenCurve, "SLUS-20946"), -1) + 1 == 0 ||
          store.GetInt(PerGameKey(Keys::kScreenCurve, "SLUS-20946"), -1) == -1);
    CHECK(m.State().settings.Get(SettingId::ScreenCurve) == 30);
}

void GlobalOnlyRowsLockInPerGame() {
    MemorySettingsStore store;
    SetDefaults(store);
    MenuController m(store);
    m.Open(Context());
    m.GoTo(MenuTab::Settings);
    m.MutableState().settings.scope = Scope::PerGame;
    const auto widgets = VrMenu::Layout(m.State());
    const MenuWidget* pauses =
        Find(widgets, MenuItem::Setting, static_cast<int>(SettingId::MenuPausesGame));
    CHECK(pauses && pauses->disabled && !pauses->tooltip.empty());
}

/// PSXR host3d: the Graphics list starts with the 3D rows; scrolls down until `id`'s row is in view.
void ScrollTo(MenuController& m, SettingId id) {
    float& scroll = m.MutableState().scroll[static_cast<std::size_t>(m.State().section)];
    for (scroll = 0.0f; scroll < 4000.0f; scroll += 20.0f) {
        if (Find(VrMenu::Layout(m.State()), MenuItem::Setting, static_cast<int>(id))) {
            scroll += 120.0f; // the whole row in view, not clipped at the list's edge
            return;
        }
    }
    scroll = 0.0f;
}

void BackgroundShowsKeyColor() {
    MemorySettingsStore store;
    SetDefaults(store);
    MenuController m(store);
    m.Open(Context());
    m.GoTo(MenuTab::Settings);
    m.MutableState().section = MenuSection::Display;
    ScrollTo(m, SettingId::Background);
    CHECK(!Find(VrMenu::Layout(m.State()), MenuItem::Setting, static_cast<int>(SettingId::KeyColor)));
    const auto widgets = VrMenu::Layout(m.State());
    const MenuWidget* bg =
        Find(widgets, MenuItem::Setting, static_cast<int>(SettingId::Background));
    CHECK(bg != nullptr);
    if (bg) {
        // Its third segment: Chroma Key.
        const float x = bg->control.x0 + bg->control.W() * (2.5f / 3.0f);
        Click(m, MenuItem::Setting, static_cast<int>(SettingId::Background), x);
    }
    CHECK(store.GetInt(Keys::kBackground, -1) == Keys::kBackgroundChromaKey);
    // The 3D, Diorama and Picture rows push Key Colour down: scrolled until it shows (only once
    // Chroma Key is chosen does it exist).
    ScrollTo(m, SettingId::KeyColor);
    CHECK(Find(VrMenu::Layout(m.State()), MenuItem::Setting, static_cast<int>(SettingId::KeyColor)));
    // Without passthrough the Background has two choices.
    MenuContext c = Context();
    c.passthrough_ok = false;
    m.Open(c);
    m.GoTo(MenuTab::Settings);
    m.MutableState().section = MenuSection::Display;
    ScrollTo(m, SettingId::Background);
    const std::vector<MenuWidget> without = VrMenu::Layout(m.State());
    bg = Find(without, MenuItem::Setting, static_cast<int>(SettingId::Background));
    CHECK(bg && bg->options.size() == 2);
}

void ImmersiveLocked() {
    MemorySettingsStore store;
    SetDefaults(store);
    MenuController m(store);
    // PSXR host3d: Immersive Mode, locked while the game's core says it has no Immersive.
    MenuContext ctx = Context();
    ctx.three_d.known = true;
    ctx.three_d.immersive = true;
    ctx.three_d.immersive_ok = false;
    m.Open(ctx);
    m.GoTo(MenuTab::Settings);
    m.MutableState().section = MenuSection::Immersive;
    const std::vector<MenuWidget> widgets = VrMenu::Layout(m.State());
    const MenuWidget* row =
        Find(widgets, MenuItem::Setting, static_cast<int>(SettingId::ImmersiveMode));
    CHECK(row != nullptr);
    if (row) {
        CHECK(row->disabled && row->tooltip == "This game has no Immersive yet.");
        // Its second segment: On.
        const float x = row->control.x0 + row->control.W() * 0.75f;
        Click(m, MenuItem::Setting, static_cast<int>(SettingId::ImmersiveMode), x);
    }
    CHECK(!store.GetBool(Keys::kImmersiveMode, true));
}

void RowsFollowConsoleAndControllers() {
    SettingState s;
    s.console = Console::PS2;
    s.profile = Profile::Frame;
    CHECK(GetRows(MenuSection::Buttons, s).size() == 1); // Left Stick
    s.profile = Profile::Quest;
    CHECK(GetRows(MenuSection::Buttons, s).size() == 3); // Face Buttons, Shoulders, Left Stick
    s.console = Console::PSP;
    CHECK(GetRows(MenuSection::Buttons, s).size() == 2); // no Shoulders
}

void GamesPlay() {
    MemorySettingsStore store;
    SetDefaults(store);
    MenuController m(store);
    MenuContext c = Context();
    auto list = std::make_shared<FrameXr::Menu::GamesSnapshot>();
    FrameXr::Menu::GameEntry a, b;
    a.path = "/a.chd";
    a.title = "A Game";
    a.system = FrameXr::Menu::GameSystem::PS2;
    b.path = "/b.cue";
    b.title = "B Game";
    b.system = FrameXr::Menu::GameSystem::PS1;
    list->games = {a, b};
    c.games = list;
    c.running = "/a.chd";
    m.Open(c);
    m.GoTo(MenuTab::Games);
    CHECK(Has(Click(m, MenuItem::GameTile, 0), MenuAction::Close)); // the running one: back to it
    Click(m, MenuItem::GameTile, 1);
    CHECK(m.State().games.popup == MenuGames::Popup::Question);
    const auto events = Click(m, MenuItem::PopupOption, MenuGames::Start);
    bool play = false;
    for (const MenuEvent& e : events) {
        play |= e.action == MenuAction::PlayGame && e.path == "/b.cue";
    }
    CHECK(play);
    // No game runs (Close Game): a tile starts its game without the question.
    c.running.clear();
    m.Open(c);
    m.GoTo(MenuTab::Games);
    bool direct = false;
    for (const MenuEvent& e : Click(m, MenuItem::GameTile, 0)) {
        direct |= e.action == MenuAction::PlayGame && e.path == "/a.chd";
    }
    CHECK(direct);
    CHECK(m.State().games.popup == MenuGames::Popup::None);
}

} // namespace

void ShareButtonsAndListening() {
    MemorySettingsStore store;
    SetDefaults(store);
    MenuController m(store);
    m.Open(Context());
    m.GoTo(MenuTab::Controls);
    CHECK(Has(Click(m, MenuItem::EditControls), MenuAction::EditControls));
    CHECK(m.State().page == MenuPage::EditControls);
    // Share Buttons: Off by default, a switch on Edit Controls, remembered for every game even
    // while the Controls tab shows the game's own table.
    CHECK(!store.GetBool(Keys::kShareButtons, true));
    m.MutableState().settings.scope = Scope::PerGame;
    const int share = static_cast<int>(SettingId::ShareButtons);
    std::vector<MenuWidget> widgets = VrMenu::Layout(m.State());
    const MenuWidget* row = Find(widgets, MenuItem::Setting, share);
    CHECK(row && !row->disabled && row->tooltip == GetSettingRow(SettingId::ShareButtons).tooltip);
    Click(m, MenuItem::Setting, share);
    CHECK(store.GetBool(Keys::kShareButtons, false));
    SettingValue own;
    CHECK(!store.Get(PerGameKey(Keys::kShareButtons, "SLUS-20946"), &own));
    CHECK(m.State().settings.IsOn(SettingId::ShareButtons));
    // A control listens (the chips come from the host): only Cancel is for the menu, the beam
    // and the pad's presses are the answer.
    MenuEditChip chip;
    chip.name = "Cross";
    chip.binding = "A";
    chip.rect = {40, 120, 176, 162};
    m.MutableState().edit.chips = {chip};
    m.MutableState().edit.listening = 0;
    widgets = VrMenu::Layout(m.State());
    row = Find(widgets, MenuItem::Setting, share);
    CHECK(row && row->disabled);
    CHECK(Click(m, MenuItem::Setting, share).empty());
    CHECK(store.GetBool(Keys::kShareButtons, false));
    MenuPad pad;
    pad.b = true;
    CHECK(m.Pad(pad).empty());
    CHECK(m.State().page == MenuPage::EditControls);
    CHECK(Has(Click(m, MenuItem::EditCancel), MenuAction::EditCancel));
    // The press that answered is not a click when it is let go.
    m.MutableState().edit.listening = -1;
    widgets = VrMenu::Layout(m.State());
    const MenuWidget* reset = Find(widgets, MenuItem::EditReset);
    CHECK(reset != nullptr);
    if (reset) {
        m.Pointer(reset->rect.Cx(), reset->rect.Cy(), true);
        m.SwallowPress();
        CHECK(m.Pointer(reset->rect.Cx(), reset->rect.Cy(), false).empty());
    }
}

int main() {
    Defaults();
    TabsWithBumpers();
    MainActions();
    SettingsGoToTheStore();
    GlobalOnlyRowsLockInPerGame();
    BackgroundShowsKeyColor();
    ImmersiveLocked();
    RowsFollowConsoleAndControllers();
    GamesPlay();
    ShareButtonsAndListening();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
