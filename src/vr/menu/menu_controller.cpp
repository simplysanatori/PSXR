// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: after Boto VR's VrUi::Activate (VrUi.cpp, 51cf92b46c).

#include "vr/menu/menu_controller.h"

#include "vr/framegen/dll_files.h" // PSXR frame gen

#include "vr/settings_keys.h"
#include "vr/diorama/core_layers_state.h"
#include "vr/foveation/foveation_state.h" // PSXR foveation
#include "vr/mods/mods_menu.h"

#include <algorithm>
#include <array>
#include <utility>

namespace PSXR::VR::UI {
namespace {

using Kind = MenuWidget::Kind;

constexpr std::array kTabs{MenuTab::Main, MenuTab::Games, MenuTab::Position, MenuTab::Controls,
                           MenuTab::Mods, MenuTab::Settings};

bool HasPopup(const std::vector<MenuWidget>& widgets) {
    return std::any_of(widgets.begin(), widgets.end(),
                       [](const MenuWidget& w) { return w.item == MenuItem::PopupOption; });
}

bool IsRowControl(const MenuWidget& w) {
    return w.kind == Kind::Segmented || w.kind == Kind::Slider;
}

} // namespace

bool PadFocusable(const MenuWidget& w, bool popup) {
    if (w.disabled || w.item == MenuItem::None) {
        return false;
    }
    if (popup) {
        return w.item == MenuItem::PopupOption;
    }
    switch (w.kind) {
    case Kind::Option:
    case Kind::Menu:
    case Kind::Popup:
    case Kind::Scrollbar:
    case Kind::GameOptions:
        return false;
    default:
        break;
    }
    return !w.clipped || w.clip.Contains(w.rect.Cx(), w.rect.Cy());
}

const MenuWidget* PadStep(const std::vector<MenuWidget>& widgets, const MenuWidget& from, int dx,
                          int dy) {
    const bool popup = HasPopup(widgets);
    const float x = from.rect.Cx(), y = from.rect.Cy();
    const MenuWidget* best = nullptr;
    float best_cost = 0.0f;
    for (const MenuWidget& w : widgets) {
        if (!PadFocusable(w, popup)) {
            continue;
        }
        const float along = dx != 0 ? (w.rect.Cx() - x) * static_cast<float>(dx)
                                    : (w.rect.Cy() - y) * static_cast<float>(dy);
        if (along < 4.0f) {
            continue;
        }
        const float aside = dx != 0 ? std::max({w.rect.y0 - y, y - w.rect.y1, 0.0f})
                                    : std::max({w.rect.x0 - x, x - w.rect.x1, 0.0f});
        const float cost = along + aside * 4.0f;
        if (!best || cost < best_cost) {
            best = &w;
            best_cost = cost;
        }
    }
    return best;
}

MenuController::MenuController(SettingsStore& store) : m_store(store) {}

void MenuController::Open(const MenuContext& context) {
    m_context = context;
    MenuState state;
    state.tab = m_state.tab; // the tab it was on last
    state.section = m_state.section;
    state.controls_page = m_state.controls_page;
    state.title = context.title;
    state.can_flat = context.can_flat;
    state.games.list = context.games;
    state.games.running = context.running;
    state.games.has_window = true;
    state.games.UpdateShown();
    state.settings.has_game = !context.game.empty();
    state.settings.console = context.console;
    state.settings.profile = context.profile;
    state.settings.passthrough_ok = context.passthrough_ok;
    state.settings.can_curve = context.can_curve;
    state.settings.three_d = context.three_d;
    state.settings.immersive_ok = context.three_d.immersive_ok;
    // PSXR diorama: what the running core says of its layers.
    state.settings.layers_ok =
        Diorama::CurrentCoreState() == Diorama::CoreLayersState::Is2D;
    state.settings.game_3d = Diorama::CurrentCoreState() == Diorama::CoreLayersState::Has3D;
    state.settings.can_foveate = Foveation::DeviceCanFoveate(); // PSXR foveation
    state.settings.scope = Scope::Global;
    m_state = std::move(state);
    Refresh();
}

void MenuController::Refresh() {
    m_state.settings.values = ReadSettings(m_store, m_context.game);
    m_state.settings.lossless_dll = FrameGen::LosslessDllFound(); // PSXR frame gen
}

void MenuController::GoTo(MenuTab tab) {
    m_state.tab = tab;
    m_state.page = MenuPage::Main;
    m_state.open_setting = SettingId::None;
    m_state.open_scope = m_state.open_pad_scope = false;
    m_state.games.popup = MenuGames::Popup::None;
    if (tab == MenuTab::Games) {
        m_state.games.UpdateShown();
    }
}

void MenuController::Write(SettingId id, double value, std::vector<MenuEvent>* events) {
    // A row that is the same for every game is written as that (Share Buttons on Edit Controls,
    // which has no scope of its own).
    const Scope scope =
        GetSettingRow(id).scope == Scope::Global ? Scope::Global : m_state.settings.scope;
    WriteSetting(m_store, id, value, scope, m_context.game);
    Refresh();
    events->push_back({MenuAction::SettingChanged, static_cast<int>(id), {}});
}

void MenuController::ChangeSetting(const MenuWidget& w, float x, std::vector<MenuEvent>* events) {
    const auto id = static_cast<SettingId>(w.index);
    const SettingRow& row = GetSettingRow(id);
    switch (row.kind) {
    case RowKind::Switch:
        Write(id, m_state.settings.IsOn(id) ? 0.0 : 1.0, events);
        break;
    case RowKind::Segmented: {
        const std::vector<SettingOption> options = GetOptions(row, m_state.settings);
        const int option = VrMenu::OptionAt(w, x);
        if (option >= 0 && option < static_cast<int>(options.size())) {
            const double value = options[static_cast<size_t>(option)].value;
            Write(id, value, events);
        }
        break;
    }
    case RowKind::Slider:
        Write(id, SliderValue(row, VrMenu::SliderAt(w, x)), events);
        break;
    case RowKind::Dropdown:
        m_state.open_setting = id;
        break;
    case RowKind::Header:
        break;
    }
}

void MenuController::ChoosePopup(int index, std::vector<MenuEvent>* events) {
    if (std::exchange(m_state.open_scope, false)) {
        if (const std::optional<MenuSection> section =
                m_state.tab == MenuTab::Position   ? std::optional{MenuSection::Screen}
                : m_state.tab == MenuTab::Controls ? std::optional{MenuSection::Buttons}
                : m_state.tab == MenuTab::Settings ? std::optional{m_state.section}
                                                   : std::nullopt) {
            UseGlobalValues(m_store, *section, m_context.game);
            Refresh();
        }
        return;
    }
    if (std::exchange(m_state.open_pad_scope, false)) {
        m_state.pad_scope = Scope::Global;
        events->push_back({MenuAction::PadScope, 0, {}});
        return;
    }
    if (const auto popup = std::exchange(m_state.games.popup, MenuGames::Popup::None);
        popup != MenuGames::Popup::None) {
        MenuGames& games = m_state.games;
        if (popup == MenuGames::Popup::Sort) {
            games.sort = static_cast<FrameXr::Menu::GamesSort>(index);
            games.scroll = 0.0f;
            games.UpdateShown();
        } else if (popup == MenuGames::Popup::Options && index == MenuGames::Play) {
            if (games.game == games.running) {
                events->push_back({MenuAction::Close, 0, {}});
            } else if (games.running.empty()) {
                // Nothing runs that would close: no question.
                events->push_back({MenuAction::PlayGame, 0, games.game});
            } else {
                games.popup = MenuGames::Popup::Question;
            }
        } else if (popup == MenuGames::Popup::Question && index == MenuGames::Start) {
            events->push_back({MenuAction::PlayGame, 0, games.game});
        }
        return;
    }
    if (const SettingId id = std::exchange(m_state.open_setting, SettingId::None);
        id != SettingId::None) {
        const std::vector<SettingOption> options = GetOptions(GetSettingRow(id), m_state.settings);
        if (id == SettingId::ImportLosslessDll) { // PSXR frame gen: copies it, stores nothing
            const std::vector<std::string> files = FrameGen::ImportChoices();
            if (index >= 0 && index < static_cast<int>(files.size())) {
                FrameGen::ImportLosslessDllAsync(files[static_cast<size_t>(index)]);
            }
            return;
        }
        if (index >= 0 && index < static_cast<int>(options.size())) {
            Write(id, options[static_cast<size_t>(index)].value, events);
        }
    }
}

std::vector<MenuEvent> MenuController::Activate(const MenuWidget& w, float x) {
    std::vector<MenuEvent> events;
    const int option = VrMenu::OptionAt(w, x);
    switch (w.item) {
    case MenuItem::TabMain:
        GoTo(MenuTab::Main);
        break;
    case MenuItem::TabGames:
        GoTo(MenuTab::Games);
        break;
    case MenuItem::TabPosition:
        GoTo(MenuTab::Position);
        break;
    case MenuItem::TabControls:
        GoTo(MenuTab::Controls);
        break;
    case MenuItem::TabSettings:
        GoTo(MenuTab::Settings);
        break;
    case MenuItem::TabMods:
        GoTo(MenuTab::Mods);
        break;
    case MenuItem::Mods:
        return Mods::Activate(&m_state, w);
    case MenuItem::Resume:
        events.push_back({MenuAction::Close});
        break;
    case MenuItem::QuickSave:
        events.push_back({MenuAction::QuickSave});
        events.push_back({MenuAction::Close});
        break;
    case MenuItem::QuickLoad:
        events.push_back({MenuAction::QuickLoad});
        events.push_back({MenuAction::Close});
        break;
    case MenuItem::SaveState:
        m_state.page = MenuPage::Save;
        break;
    case MenuItem::LoadState:
        m_state.page = MenuPage::Load;
        break;
    case MenuItem::Back:
        m_state.page = MenuPage::Main;
        break;
    case MenuItem::Slot:
        events.push_back({m_state.page == MenuPage::Save ? MenuAction::SaveSlot : MenuAction::LoadSlot,
                          w.index});
        events.push_back({MenuAction::Close});
        break;
    case MenuItem::Restart:
        events.push_back({MenuAction::Restart});
        events.push_back({MenuAction::Close});
        break;
    case MenuItem::Screenshot:
        events.push_back({MenuAction::Close});
        events.push_back({MenuAction::Screenshot});
        break;
    case MenuItem::Analog:
        events.push_back({MenuAction::Analog});
        break;
    case MenuItem::Home:
        events.push_back({MenuAction::Close});
        events.push_back({MenuAction::Home});
        break;
    case MenuItem::FastForward:
        events.push_back({MenuAction::FastForward});
        break;
    case MenuItem::Stop:
        events.push_back({MenuAction::Stop});
        events.push_back({MenuAction::Close});
        break;
    case MenuItem::SwitchToFlat:
        events.push_back({MenuAction::Close});
        events.push_back({MenuAction::SwitchToFlat});
        break;
    case MenuItem::ResetScreen:
        events.push_back({MenuAction::ResetPosition});
        break;
    case MenuItem::ControlsPage:
        if (option >= 0) {
            m_state.controls_page = option;
        }
        break;
    case MenuItem::ControlsScope:
        // Global is what the menu of the dots has: the game's own controls go with it.
        if (option == 1 && m_state.pad_scope != Scope::PerGame) {
            m_state.pad_scope = Scope::PerGame;
            events.push_back({MenuAction::PadScope, 1});
        } else if (option == 0 && m_state.pad_scope == Scope::PerGame) {
            m_state.open_pad_scope = true;
        }
        break;
    case MenuItem::ControlsMore:
        m_state.open_pad_scope = true;
        break;
    case MenuItem::EditControls:
        m_state.page = MenuPage::EditControls;
        events.push_back({MenuAction::EditControls});
        break;
    case MenuItem::EditChip:
        events.push_back({MenuAction::EditChip, w.index});
        break;
    case MenuItem::EditCancel:
        events.push_back({MenuAction::EditCancel});
        break;
    case MenuItem::EditReset:
        events.push_back({MenuAction::EditReset});
        break;
    case MenuItem::EditDone:
        m_state.page = MenuPage::Main;
        break;
    case MenuItem::Section:
        if (option >= 0) {
            const std::vector<MenuSection> sections = SectionsOf(MenuTab::Settings);
            if (option < static_cast<int>(sections.size())) {
                m_state.section = sections[static_cast<size_t>(option)];
            }
        }
        break;
    case MenuItem::Setting:
        ChangeSetting(w, x, &events);
        break;
    case MenuItem::Scope:
        if (option >= 0) {
            m_state.settings.scope = static_cast<Scope>(option);
        }
        break;
    case MenuItem::ScopeMore:
        m_state.open_scope = true;
        break;
    case MenuItem::GameTile:
    case MenuItem::GameOptions:
        if (const FrameXr::Menu::GameEntry* game = m_state.games.Find(w.index)) {
            m_state.games.game = game->path;
            if (w.item == MenuItem::GameOptions) {
                m_state.games.popup = MenuGames::Popup::Options;
            } else if (game->path == m_state.games.running) {
                events.push_back({MenuAction::Close});
            } else if (m_state.games.running.empty()) {
                events.push_back({MenuAction::PlayGame, 0, game->path});
            } else {
                m_state.games.popup = MenuGames::Popup::Question;
            }
        }
        break;
    case MenuItem::GamesChip:
        m_state.games.chip = static_cast<FrameXr::Menu::SystemFilter>(w.index);
        if (w.active && !m_state.games.search.empty()) {
            m_state.games.chip = FrameXr::Menu::SystemFilter::All;
        }
        m_state.games.scroll = 0.0f;
        m_state.games.UpdateShown();
        break;
    case MenuItem::GamesSearch:
        m_state.games.typing = true;
        m_state.games.scroll = 0.0f;
        break;
    case MenuItem::GamesSearchClear:
        m_state.games.search.clear();
        m_state.games.scroll = 0.0f;
        m_state.games.UpdateShown();
        break;
    case MenuItem::GamesKey:
        m_state.games.Type(static_cast<char>(w.index));
        break;
    case MenuItem::GamesSort:
        m_state.games.popup = MenuGames::Popup::Sort;
        break;
    case MenuItem::PopupOption:
        ChoosePopup(w.index, &events);
        break;
    case MenuItem::GamesAddFolder: // the folders page is not in PSXR yet
    case MenuItem::AutosaveCard:
    case MenuItem::AutosaveEntry:
    case MenuItem::AutosaveList:
    case MenuItem::AutosaveSettings:
    case MenuItem::UndoLoad:
    case MenuItem::Scrollbar:
    case MenuItem::Popup:
    case MenuItem::None:
        break;
    }
    return events;
}

std::vector<MenuEvent> MenuController::Pointer(float x, float y, bool pressed) {
    std::vector<MenuEvent> events;
    const std::vector<MenuWidget> widgets = VrMenu::Layout(m_state);
    const MenuWidget* at = x < 0.0f ? nullptr : VrMenu::At(widgets, x, y, true);
    // While a control listens for a button, only Cancel is for the menu.
    if (at && m_state.edit.listening >= 0 && at->item != MenuItem::EditCancel) {
        at = nullptr;
    }
    m_state.focus = false;
    m_state.hover = at ? at->item : MenuItem::None;
    m_state.hover_index = at ? at->index : 0;
    m_state.hover_option = at ? VrMenu::OptionAt(*at, x) : -1;
    m_state.show_tooltip = at != nullptr;
    const bool usable = at && !at->disabled;
    if (pressed && m_down_item == MenuItem::None && usable) {
        m_down_item = at->item;
        m_down_index = at->index;
    }
    const bool on_down = usable && at->item == m_down_item && at->index == m_down_index;
    m_state.pressed = pressed && on_down ? m_down_item : MenuItem::None;
    // A slider follows the beam while held.
    if (pressed && on_down && at->kind == Kind::Slider && at->item == MenuItem::Setting) {
        ChangeSetting(*at, x, &events);
    }
    if (!pressed && m_down_item != MenuItem::None) {
        if (on_down && at->kind != Kind::Slider) {
            events = Activate(*at, x);
        }
        m_down_item = MenuItem::None;
    }
    // A click outside an open popup closes it.
    if (!pressed && at == nullptr) {
        m_state.open_setting = SettingId::None;
    }
    return events;
}

const MenuWidget* MenuController::Focused(const std::vector<MenuWidget>& widgets) const {
    const bool popup = HasPopup(widgets);
    for (const MenuWidget& w : widgets) {
        if (w.item == m_state.hover && w.index == m_state.hover_index && PadFocusable(w, popup)) {
            return &w;
        }
    }
    // None yet: the open tab's rail item, or a popup's first option.
    for (const MenuWidget& w : widgets) {
        if (PadFocusable(w, popup) && (popup || (w.kind == Kind::Rail && w.active))) {
            return &w;
        }
    }
    return nullptr;
}

void MenuController::Back(std::vector<MenuEvent>* events) {
    if (m_state.open_setting != SettingId::None || m_state.open_scope || m_state.open_pad_scope ||
        m_state.games.popup != MenuGames::Popup::None) {
        m_state.open_setting = SettingId::None;
        m_state.open_scope = m_state.open_pad_scope = false;
        m_state.games.popup = MenuGames::Popup::None;
    } else if (m_state.tab == MenuTab::Mods && Mods::Back(&m_state)) {
    } else if (m_state.games.typing && m_state.tab == MenuTab::Games) {
        m_state.games.typing = false;
    } else if (m_state.page != MenuPage::Main) {
        m_state.page = MenuPage::Main;
    } else {
        events->push_back({MenuAction::Close});
    }
}

void MenuController::SwallowPress() {
    m_down_item = MenuItem::None;
    m_state.pressed = MenuItem::None;
}

std::vector<MenuEvent> MenuController::Pad(const MenuPad& pad) {
    std::vector<MenuEvent> events;
    // While a control listens, the pad's presses are the answer, not for the menu.
    if (m_state.edit.listening >= 0) {
        return events;
    }
    if (pad.tab != 0) {
        const auto it = std::find(kTabs.begin(), kTabs.end(), m_state.tab);
        const int i = static_cast<int>(it - kTabs.begin()) + pad.tab;
        const int n = static_cast<int>(kTabs.size());
        GoTo(kTabs[static_cast<size_t>((i % n + n) % n)]);
        m_state.hover = MenuItem::None;
    }
    if (pad.b) {
        Back(&events);
        return events;
    }
    std::vector<MenuWidget> widgets = VrMenu::Layout(m_state);
    const MenuWidget* focus = Focused(widgets);
    if (!focus) {
        return events;
    }
    m_state.focus = true;
    m_state.show_tooltip = true;
    if (pad.dx != 0 && IsRowControl(*focus) && !focus->options.empty()) {
        // Left and right choose along a segmented row.
        const int count = static_cast<int>(focus->options.size());
        const int next = std::clamp(std::max(focus->selected, 0) + pad.dx, 0, count - 1);
        const std::vector<float> edges = FrameXr::Menu::Kit(1.0f).SegmentEdges(focus->control,
                                                                               focus->options);
        if (next != focus->selected) {
            const MenuWidget copy = *focus;
            const auto more = Activate(copy, (edges[static_cast<size_t>(next)] +
                                              edges[static_cast<size_t>(next) + 1]) * 0.5f);
            events.insert(events.end(), more.begin(), more.end());
        }
    } else if (pad.dx != 0 && focus->kind == Kind::Slider && focus->item == MenuItem::Setting) {
        const SettingRow& row = GetSettingRow(static_cast<SettingId>(focus->index));
        const double now = m_state.settings.Get(row.id);
        double next = now;
        if (!row.options.empty()) {
            int i = FindOption(row.options, now);
            i = std::clamp(i + pad.dx, 0, static_cast<int>(row.options.size()) - 1);
            next = row.options[static_cast<size_t>(i)].value;
        } else {
            next = std::clamp(now + row.step * pad.dx, row.minimum, row.maximum);
        }
        if (next != now) {
            Write(row.id, next, &events);
        }
    } else if (pad.dx != 0 || pad.dy != 0) {
        if (const MenuWidget* to = PadStep(widgets, *focus, pad.dx, pad.dy)) {
            focus = to;
        }
    }
    m_state.hover = focus->item;
    m_state.hover_index = focus->index;
    m_state.hover_option = focus->selected;
    if (pad.a) {
        const MenuWidget copy = *focus;
        float x = copy.rect.Cx();
        if (copy.kind == Kind::Segmented && !copy.options.empty()) {
            // A acts on the next segment (the D-Pad already chooses one).
            const std::vector<float> edges =
                FrameXr::Menu::Kit(1.0f).SegmentEdges(copy.control, copy.options);
            const size_t next = static_cast<size_t>((std::max(copy.selected, 0) + 1) %
                                                    static_cast<int>(copy.options.size()));
            x = (edges[next] + edges[next + 1]) * 0.5f;
        }
        const auto more = Activate(copy, x);
        events.insert(events.end(), more.begin(), more.end());
    }
    return events;
}

} // namespace PSXR::VR::UI
