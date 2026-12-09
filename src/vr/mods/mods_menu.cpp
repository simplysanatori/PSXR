// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: the Mods tab in PSXR's VR menu (mods_menu.h). What a press does is Azahar VR's
// MenuPanel::Click for the Mods tab's ids (origin/steam-frame 5b2071420, frame_xr/menu_panel.cpp),
// sent to the service as Azahar sends MenuCommands to its Qt side.

#include "vr/mods/mods_menu.h"

#include <algorithm>
#include <chrono>
#include <utility>

#include "vr/mods/mods_bus.h"
#include "vr/mods/mods_draw.h"

namespace PSXR::VR::Mods {

using FrameXr::Menu::Kit;
using FrameXr::Menu::Rect;
using UI::MenuEvent;
using UI::MenuItem;
using UI::MenuState;
using UI::MenuWidget;

namespace {

/// The measures of the drawing thread's kit (VrShell's px_per_dp): the hits fall where the
/// drawing puts things. Measuring only, so one a thread.
Kit& MeasureKit() {
    thread_local Kit kit(1.5f);
    return kit;
}

Pointing PointingOf(const MenuState& s) {
    Pointing p;
    if (s.hover == MenuItem::Mods) {
        p.hover = Decode(s.hover_index);
        if (s.pressed == MenuItem::Mods) {
            p.pressed = p.hover;
        }
    }
    return p;
}

Layout LayoutOf(const MenuState& s) {
    return Paint(MeasureKit(), s.mods, PointingOf(s), Pane(), false);
}

void Send(Command c, int index = -1, bool on = false, std::string id = {}) {
    TheBus().Send({c, index, on, std::move(id)});
}

} // namespace

Rect Pane() {
    constexpr float kRailW = 104.0f, kMargin = 16.0f; // vr_menu.cpp RAIL_W, MARGIN
    return {kRailW, kMargin, UI::VrMenu::WIDTH - kMargin, UI::VrMenu::HEIGHT - kMargin};
}

void AddWidgets(const MenuState& state, std::vector<MenuWidget>* out) {
    MenuWidget pane;
    pane.kind = MenuWidget::Kind::Mods;
    pane.rect = Pane();
    out->push_back(pane);
    const Layout layout = LayoutOf(state);
    for (const Hit& h : layout.hits) {
        MenuWidget w;
        // The scrim and the scrollbar: the beam's, never the D-Pad's (PadFocusable leaves out
        // scrollbars; with no list of the menu's own, VrMenu draws nothing for them).
        w.kind = h.t.id == Id::Scrim || h.t.id == Id::Scrollbar ? MenuWidget::Kind::Scrollbar
                                                                : MenuWidget::Kind::Mods;
        w.item = MenuItem::Mods;
        w.index = Encode(h.t);
        w.rect = h.r;
        w.tooltip = h.tooltip;
        w.disabled = h.disabled;
        out->push_back(std::move(w));
    }
}

void Draw(Kit* kit, const MenuState& state) {
    Paint(*kit, state.mods, PointingOf(state), Pane(), true);
}

std::vector<MenuEvent> Activate(MenuState* state, const MenuWidget& widget) {
    std::vector<MenuEvent> events;
    ModsViewState& v = state->mods.view;
    const ModsModel& m = state->mods.model;
    const Target t = Decode(widget.index);
    const auto id_at = [](const auto& list, int i) -> std::string {
        return i >= 0 && i < static_cast<int>(list.size()) ? list[static_cast<std::size_t>(i)].id
                                                            : std::string{};
    };
    switch (t.id) {
    case Id::ModsSegment:
        if (t.index >= 0 && t.index <= 2 && static_cast<int>(v.segment) != t.index) {
            v.segment = static_cast<ModsSegment>(t.index);
            v.scroll = 0.0f;
        }
        break;
    case Id::DownloadCheats:
        Send(Command::DownloadCheats);
        break;
    case Id::Cheat:
        if (t.index >= 0 && t.index < static_cast<int>(m.cheats.cheats.size())) {
            const CheatItem& c = m.cheats.cheats[static_cast<std::size_t>(t.index)];
            if (!c.enabled && !c.version_note.empty()) {
                v.confirm_cheat = t.index; // Azahar compat: "This May Not Work" first
                v.confirm_key = c.name;
            } else {
                Send(Command::SetCheat, t.index, !c.enabled);
            }
        }
        break;
    case Id::CheatsOtherVersion:
        v.cheats_other_open = !v.cheats_other_open;
        break;
    case Id::CheatGroup: { // RC3 (menu_panel.cpp): a category opens or closes
        const std::vector<std::string> cats = CheatCategories(m.cheats);
        if (t.index >= 0 && t.index < static_cast<int>(cats.size())) {
            const std::string& cat = cats[static_cast<std::size_t>(t.index)];
            if (!v.cheats_toggled_groups.erase(cat)) {
                v.cheats_toggled_groups.insert(cat);
            }
        }
        break;
    }
    case Id::InstallMods:
        v.mods_page = ModsPage::Install;
        v.scroll = 0.0f;
        Send(Command::LoadCatalog);
        break;
    case Id::ModsBack:
        v.mods_page = ModsPage::Loaded;
        v.scroll = 0.0f;
        break;
    case Id::Mod:
        if (t.index >= 0 && t.index < static_cast<int>(m.mods.loaded.size())) {
            const ModRow& r = m.mods.loaded[static_cast<std::size_t>(t.index)];
            Send(Command::SetMod, -1, !r.active, r.id);
        }
        break;
    case Id::ModRemove:
        Send(Command::RemoveMod, -1, false, id_at(m.mods.loaded, t.index));
        break;
    case Id::ModInstall:
        Send(Command::InstallMod, -1, false, id_at(m.mods.available, t.index));
        break;
    case Id::CustomTextures:
        Send(Command::SetCustomTextures, -1, !m.textures.custom_textures);
        break;
    case Id::TexturePreload:
        Send(Command::SetPreload, -1, !m.textures.preload);
        break;
    case Id::TexturePack:
        if (t.index >= 0 && t.index < static_cast<int>(m.textures.packs.size())) {
            const TexturePackItem& p = m.textures.packs[static_cast<std::size_t>(t.index)];
            Send(Command::SetPack, -1, !p.active, p.id);
        }
        break;
    case Id::PackDelete:
        Send(Command::AskDeletePack, -1, false, id_at(m.textures.packs, t.index));
        break;
    case Id::DownloadPacks:
    case Id::UpdateNote:
        v.textures_page = TexturesPage::Download;
        v.scroll = 0.0f;
        Send(Command::LoadCatalog);
        break;
    case Id::TexturesBack:
        v.textures_page = TexturesPage::Packs;
        v.scroll = 0.0f;
        break;
    case Id::PackDownload:
        Send(Command::DownloadPack, -1, false, id_at(m.textures.downloads, t.index));
        break;
    case Id::PackCancel:
        Send(Command::CancelPack, -1, false, id_at(m.textures.downloads, t.index));
        break;
    case Id::RestartGame:
        events.push_back({UI::MenuAction::Restart});
        events.push_back({UI::MenuAction::Close});
        break;
    case Id::DialogConfirm:
        if (v.confirm_cheat >= 0) {
            Send(Command::SetCheat, v.confirm_cheat, true);
            v.confirm_cheat = -1;
            v.confirm_key.clear();
        } else {
            Send(Command::DialogConfirm);
        }
        break;
    case Id::DialogCancel:
        if (v.confirm_cheat >= 0) {
            v.confirm_cheat = -1;
            v.confirm_key.clear();
        } else {
            Send(Command::DialogCancel);
        }
        break;
    case Id::Scrollbar: {
        // A press on the bar pages the list (Azahar's track press), down until the end, then
        // back up: the beam's way through a long list until the menu's drag reaches this tab.
        const Layout layout = LayoutOf(*state);
        if (layout.max_scroll > 0.0f) {
            const float page = std::max(layout.scroll_step, layout.bar.list.H() - 48.0f);
            v.scroll = v.scroll >= layout.max_scroll - 0.5f ? 0.0f
                                                            : std::min(layout.max_scroll,
                                                                       v.scroll + page);
        }
        break;
    }
    case Id::ModNote:
    case Id::PackNote:
    case Id::Scrim:
    case Id::None:
        break;
    }
    return events;
}

bool Back(MenuState* state) {
    ModsViewState& v = state->mods.view;
    if (v.confirm_cheat >= 0) {
        v.confirm_cheat = -1;
        v.confirm_key.clear();
        return true;
    }
    if (state->mods.model.dialog.kind != ModsDialogKind::None) {
        Send(Command::DialogCancel);
        return true;
    }
    if (v.segment == ModsSegment::Mods && v.mods_page == ModsPage::Install) {
        v.mods_page = ModsPage::Loaded;
        v.scroll = 0.0f;
        return true;
    }
    if (v.segment == ModsSegment::Textures && v.textures_page == TexturesPage::Download) {
        v.textures_page = TexturesPage::Packs;
        v.scroll = 0.0f;
        return true;
    }
    return false;
}

void Sync(MenuState* state) {
    ModsView& mv = state->mods;
    ModsModel next;
    if (TheBus().Newer(mv.model.serial, &next)) {
        // A new game, or none: the tab starts over.
        if (next.console != mv.model.console || next.has_game != mv.model.has_game) {
            mv.view = {};
        }
        mv.model = std::move(next);
    }
    // The progress rings turn 15 steps a second while something runs (Azahar's spin).
    const bool busy = mv.model.cheats.download == DownloadState::Downloading ||
                      mv.model.textures.downloading || mv.model.mods.busy ||
                      (mv.model.mods.catalog == CatalogState::Loading);
    if (busy && state->tab == UI::MenuTab::Mods) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        const int spin =
            static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count() /
                             66);
        mv.model.cheats.spin = mv.model.textures.spin = mv.model.mods.spin = spin;
    }
    if (state->tab != UI::MenuTab::Mods) {
        return;
    }
    // The scroll stays within the list, and the D-Pad's row shows whole.
    const Layout layout = LayoutOf(*state);
    mv.view.max_scroll = layout.max_scroll;
    mv.view.scroll_step = layout.scroll_step;
    mv.view.scroll = std::clamp(mv.view.scroll, 0.0f, layout.max_scroll);
    if (state->focus && state->hover == MenuItem::Mods && layout.bar.Valid()) {
        const Target t = Decode(state->hover_index);
        for (const Hit& h : layout.hits) {
            if (!(h.t == t)) {
                continue;
            }
            const Rect& list = layout.bar.list;
            // A hit is cut to the list: a row half out is shorter than the D-Pad's step.
            if (h.r.y1 >= list.y1 - 0.5f && mv.view.scroll < layout.max_scroll) {
                mv.view.scroll = std::min(layout.max_scroll, mv.view.scroll + layout.scroll_step);
            } else if (h.r.y0 <= list.y0 + 0.5f && mv.view.scroll > 0.0f) {
                mv.view.scroll = std::max(0.0f, mv.view.scroll - layout.scroll_step);
            }
            break;
        }
    }
}

// ---- The bus ----

void Bus::Publish(ModsModel m) {
    std::lock_guard lock(mutex);
    m.serial = ++serial;
    model = std::move(m);
}

bool Bus::Newer(uint64_t have, ModsModel* out) const {
    std::lock_guard lock(mutex);
    if (serial == have) {
        return false;
    }
    *out = model;
    return true;
}

void Bus::Send(CommandMsg msg) {
    std::lock_guard lock(mutex);
    commands.push_back(std::move(msg));
}

std::deque<CommandMsg> Bus::Take() {
    std::lock_guard lock(mutex);
    return std::exchange(commands, {});
}

Bus& TheBus() {
    static Bus bus;
    return bus;
}

} // namespace PSXR::VR::Mods
