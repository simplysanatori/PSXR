// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_mods.h"

#include <map>
#include <set>
#include <string>
#include <utility>

#include "frame_xr/menu/mods_tab.h"
#include "vr/log.h"
#include "frame_xr/menu/cheat_entry.h"
#include "vr/mods/cheat_codes.h"
#include "vr/mods/mods_bus.h"
#include "vr/shared_menu/menu_keyboard.h"
#include "vr/shared_menu/menu_rows.h"

namespace PSXR::VR::SharedMenu {

namespace {

using Menu::Id;
using Menu::Target;
namespace Mods = VR::Mods;
using Mods::Command;

// MenuPanel's own members for the tab (one menu a process).
long long g_catalog_ask_ms = -1;
long long g_textures_told_ms = -1;
int g_turned_off_seen = 0;
std::map<std::string, bool> g_cheats_other_open;                     ///< per game, this run
std::map<std::string, std::set<std::string>> g_cheats_toggled_groups; ///< per game, this run
std::string g_game_seen;
Mods::TabCaps g_caps; ///< the service's, as FillMods read them

void Ask(Command c, std::string text = {}, int value = 0) {
    VR_LOG_INFO("menu: mods: %s%s%s", Mods::CommandName(c), text.empty() ? "" : " ",
                text.c_str());
    Mods::TheBus().Send({c, std::move(text), value});
}

int Spin(long long now_ms) {
    return static_cast<int>(now_ms / 66); // 15 steps a second (Azahar's)
}

// PSXR next-files: Add Cheat (Azahar's FrameCheats::AskName and AskCode, frame_alt_cheats.cpp's
// for its other cores): a name, then the code in the console's form, on the game's keyboard over
// the menu; the mods service keeps it, on.
void AskCode(const std::string& console, const std::string& name) {
    Swkbd::Spec spec;
    spec.hint = Mods::Codes::CodeHint(console);
    spec.max_length = 4000;
    spec.multiline = true;
    spec.buttons = {{"Cancel", 0, false}, {"Add", 1, true}};
    spec.validate = [console](const std::string& text) {
        std::string code;
        return Mods::Codes::NormalizeTyped(text, console, code);
    };
    spec.over_menu = true;
    OpenGameKeyboard(std::move(spec), [console, name](const SwkbdOutcome& o) {
        std::string code;
        if (!o.shown || o.button != 1 || !Mods::Codes::NormalizeTyped(o.text, console, code).empty()) {
            return;
        }
        Ask(Command::AddCheat, name + "\n" + o.text);
    });
    VR_LOG_INFO("menu: add cheat: code");
}

void AskName(const std::string& console) {
    Swkbd::Spec spec;
    spec.hint = "Cheat Name";
    spec.max_length = 60;
    spec.buttons = {{"Cancel", 0, false}, {"Next", 1, true}};
    spec.validate = [](const std::string& text) { return Menu::CheckCheatName(text); };
    spec.over_menu = true;
    if (OpenGameKeyboard(std::move(spec), [console](const SwkbdOutcome& o) {
            if (o.shown && o.button == 1) {
                AskCode(console, o.text);
            }
        })) {
        VR_LOG_INFO("menu: add cheat: name");
    }
}

/// The browser's scroll goes back to the top of the tab it shows on.
void TabScrollTop(Menu::MenuView& view) {
    view.scroll[static_cast<std::size_t>(view.tab)] = 0.0f;
}

} // namespace

// Azahar's ZipShown: Install from Zip's page shows (over the segment and page it came from).
bool ZipShown(const Menu::MenuModel& model, const Menu::MenuView& view) {
    const auto& zip = model.mods.zip;
    if (!zip.open) {
        return false;
    }
    if (zip.target == Menu::ZipTarget::Shaders || zip.target == Menu::ZipTarget::LosslessDll) {
        return view.tab == Menu::Tab::Settings && view.section == Menu::SettingsSection::Graphics;
    }
    if (view.tab != Menu::Tab::Mods) {
        return false;
    }
    if (zip.target == Menu::ZipTarget::Cheats) {
        return view.mods_segment == Menu::ModsSegment::Cheats;
    }
    if (zip.target == Menu::ZipTarget::Textures) {
        return view.mods_segment == Menu::ModsSegment::Textures &&
               view.textures_page == Menu::TexturesPage::Download;
    }
    return zip.target == Menu::ZipTarget::Mods && view.mods_segment == Menu::ModsSegment::Mods &&
           view.mods_page == Menu::ModsPage::Install;
}

void OpenFileBrowser(Menu::ZipTarget target, bool per_game, const std::string& current) {
    Ask(Command::InstallFromZip, current, static_cast<int>(target) | (per_game ? Mods::kZipPerGame : 0));
}

// MenuPanel::BuildModel, the Mods tab's part (menu_panel.cpp 1244-1700): the Qt side's model
// (here the service's) and the rings that turn while something runs.
void FillMods(Menu::MenuModel& m, Menu::MenuView& view, int64_t now_ms) {
    Mods::TabCaps caps;
    Mods::TheBus().Read(&m.mods, &caps);
    Mods::TheBus().MenuShown(); // PSXR next-optimize: the converter's jobs (Azahar's menu_open_source)
    g_caps = caps;
    // The tab and its segments: what the service says the running game has (Capabilities).
    m.core.has_alt_cheats = caps.game;
    m.core.has_mods = caps.game && caps.mods;
    m.core.has_texture_packs = caps.game && caps.textures;
    ShowTab(m.core, Menu::Tab::Mods, caps.game);
    // Download Cheats: PS1 and PSP have libretro-database's (cheats_tab.cpp can_download).
    if (!caps.cheats_download) {
        m.core.has_alt_cheats = false;
    }
    // Another game: the Cheats list's open sections are that game's (kept per game this run).
    if (m.game_title != g_game_seen) {
        g_game_seen = m.game_title;
        view.cheats_other_open = g_cheats_other_open[m.game_title];
        view.cheats_toggled_groups = g_cheats_toggled_groups[m.game_title];
        view.mods_page = Menu::ModsPage::Loaded;
        view.textures_page = Menu::TexturesPage::Packs;
        view.confirm = {};
        view.open_link.clear();
    }
    if (m.mods.cheats.download == Menu::DownloadState::Downloading &&
        view.tab == Menu::Tab::Mods && view.mods_segment == Menu::ModsSegment::Cheats) {
        m.mods.cheats.spin = Spin(now_ms);
    }
    if ((m.mods.zip.working || m.mods.zip.loading) && ZipShown(m, view)) { // Install from Zip's ring
        m.mods.zip.spin = Spin(now_ms);
    }
    // AzaharFrame compat: the "Turned Off" snackbar shows the Mods segment once per notice.
    if (m.mods.mods.turned_off_serial != g_turned_off_seen) {
        g_turned_off_seen = m.mods.mods.turned_off_serial;
        if (!m.mods.mods.turned_off.empty()) {
            view.tab = Menu::Tab::Mods;
            view.mods_segment = Menu::ModsSegment::Mods;
            view.mods_page = Menu::ModsPage::Loaded;
            view.page = Menu::Page::Tabs;
        }
    }
    // AzaharFrame jsoncrash: Install Mods asks again until something answers.
    {
        const bool shown = view.tab == Menu::Tab::Mods &&
                           view.mods_segment == Menu::ModsSegment::Mods &&
                           view.mods_page == Menu::ModsPage::Install;
        if (!shown) {
            g_catalog_ask_ms = -1;
        } else if (Menu::ShouldAskCatalog(m.mods.mods.catalog, shown, now_ms, g_catalog_ask_ms)) {
            g_catalog_ask_ms = now_ms;
            Ask(Command::LoadModCatalog);
        }
    }
    {
        const bool shown =
            view.tab == Menu::Tab::Mods && view.mods_segment == Menu::ModsSegment::Textures;
        if (!shown) {
            g_textures_told_ms = -1;
        } else if (Menu::ShouldTellTextures(m.mods.textures.shown, now_ms, g_textures_told_ms)) {
            g_textures_told_ms = now_ms;
            Ask(Command::TexturesShown);
        }
    }
    bool spinning = m.mods.mods.catalog == Menu::CatalogState::Loading ||
                    (m.mods.mods.catalog != Menu::CatalogState::Ready &&
                     m.mods.mods.catalog != Menu::CatalogState::Failed &&
                     view.mods_page == Menu::ModsPage::Install);
    for (const auto& o : m.mods.mods.available) {
        spinning |= o.state == Menu::OfferState::Installing;
    }
    if (spinning && view.tab == Menu::Tab::Mods && view.mods_segment == Menu::ModsSegment::Mods) {
        m.mods.mods.spin = Spin(now_ms);
    }
    if (m.mods.textures.downloading && view.tab == Menu::Tab::Mods &&
        view.mods_segment == Menu::ModsSegment::Textures &&
        view.textures_page == Menu::TexturesPage::Download) {
        m.mods.textures.spin = Spin(now_ms);
    }
    // PSXR next-optimize: Azahar's, Optimize for Frame's ring while the estimate runs
    if (m.mods.textures.parts.optimize.state == Menu::OptimizeState::Checking &&
        view.tab == Menu::Tab::Mods && view.textures_page == Menu::TexturesPage::Parts) {
        m.mods.textures.parts.optimize.spin = Spin(now_ms);
    }
}

// MenuPanel::Click, the Mods tab's cases (menu_panel.cpp 3295-3710).
bool ModsClick(Target t, const Menu::MenuModel& model, Menu::MenuView& view,
               std::vector<Event>* events) {
    const auto mods_scroll = [&view] {
        view.scroll[static_cast<std::size_t>(Menu::Tab::Mods)] = 0.0f;
    };
    switch (t.id) {
    case Id::ModsSegment:
        // AzaharFrame kiufix: the index is the segment's value (ModsSegmentsShown)
        if (t.index >= 0 && t.index <= static_cast<int>(Menu::ModsSegment::PokeDaisy) &&
            Menu::ShownSegment(model.mods, static_cast<Menu::ModsSegment>(t.index)) ==
                static_cast<Menu::ModsSegment>(t.index) &&
            static_cast<Menu::ModsSegment>(t.index) != view.mods_segment) {
            static constexpr const char* kSegmentNames[] = {"Cheats",      "Mods",
                                                            "Textures",    "CTGP-7",
                                                            "Angel's Aim", "PokeDaisy"};
            VR_LOG_INFO("menu: Mods tab: %s", kSegmentNames[t.index]);
            view.mods_segment = static_cast<Menu::ModsSegment>(t.index);
            mods_scroll();
        }
        return true;
    case Id::DownloadCheats:
        Ask(Command::DownloadCheats);
        return true;
    // PSXR next-files: Add Cheat and Install Cheat File (Azahar's), Install from Zip's page
    case Id::AddCheat:
        if (!GameKeyboardOpen()) {
            AskName(ConsoleName(model.core));
        }
        return true;
    case Id::InstallCheatFile:
        mods_scroll();
        Ask(Command::InstallFromZip, {}, static_cast<int>(Menu::ZipTarget::Cheats));
        return true;
    case Id::InstallFromZip:
        if (t.index == static_cast<int>(Menu::ZipTarget::Textures) ||
            t.index == static_cast<int>(Menu::ZipTarget::Mods) ||
            t.index == static_cast<int>(Menu::ZipTarget::Cheats)) {
            mods_scroll();
            Ask(Command::InstallFromZip, {}, t.index);
        }
        return true;
    case Id::ZipBack:
        if (!model.mods.zip.working) { // B on a page that is working does nothing (Azahar's)
            TabScrollTop(view);
            Ask(Command::ZipClose);
        }
        return true;
    case Id::ZipChip:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.zip.chips.size())) {
            TabScrollTop(view);
            Ask(Command::ZipBrowse, model.mods.zip.chips[static_cast<std::size_t>(t.index)].path);
        }
        return true;
    case Id::ZipUp:
        if (model.mods.zip.can_go_up) {
            TabScrollTop(view);
            const std::string& folder = model.mods.zip.folder;
            const std::size_t slash = folder.find_last_of('/');
            Ask(Command::ZipBrowse,
                slash == std::string::npos || slash == 0 ? std::string("/") : folder.substr(0, slash));
        }
        return true;
    case Id::ZipEntry:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.zip.entries.size())) {
            const Menu::ZipEntry& e = model.mods.zip.entries[static_cast<std::size_t>(t.index)];
            const std::string& folder = model.mods.zip.folder;
            const std::string path = (folder == "/" ? folder : folder + "/") + e.name;
            if (e.folder) {
                TabScrollTop(view);
                Ask(Command::ZipBrowse, path);
            } else {
                Ask(Command::ZipPick, path);
            }
        }
        return true;
    case Id::ZipChoice:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.zip.choices.size())) {
            Ask(Command::ZipChoose, {}, t.index);
        }
        return true;
    case Id::CheatsOtherVersion: // AzaharFrame scroll: opens or closes, kept per game this session
        view.cheats_other_open = !view.cheats_other_open;
        g_cheats_other_open[model.game_title] = view.cheats_other_open;
        return true;
    case Id::CheatGroup: {
        const auto cats = Menu::CheatCategories(model.mods.cheats);
        if (t.index >= 0 && t.index < static_cast<int>(cats.size())) {
            const std::string& cat = cats[static_cast<std::size_t>(t.index)];
            if (view.cheats_toggled_groups.count(cat) > 0) {
                view.cheats_toggled_groups.erase(cat);
            } else {
                view.cheats_toggled_groups.insert(cat);
            }
            g_cheats_toggled_groups[model.game_title] = view.cheats_toggled_groups;
        }
        return true;
    }
    case Id::Cheat:
        // PSXR achievements: locked in Hardcore Mode, its tooltip says so
        if (t.index >= 0 && model.locked[static_cast<std::size_t>(Id::Cheat)] == Menu::Lock::None) {
            // AzaharFrame compat: a cheat for another version asks before it turns on
            const auto& cheats = model.mods.cheats.cheats;
            if (t.index < static_cast<int>(cheats.size())) {
                const auto& cheat = cheats[static_cast<std::size_t>(t.index)];
                if (!cheat.enabled && !cheat.version_note.empty()) {
                    view.confirm = {Id::Cheat, t.index, cheat.name};
                    return true;
                }
            }
            Ask(Command::ToggleCheat, {}, t.index);
        }
        return true;
    // AzaharFrame texui: the Mods tab's Mods and Textures segments
    case Id::CustomTextures:
        Ask(Command::CustomTextures, {}, model.mods.textures.custom_textures ? 0 : 1);
        return true;
    case Id::TexturePreload: // PSXR next-files: Azahar's; turning it on asks "Preload Textures?" first
        if (model.mods.textures.preload) {
            Ask(Command::Preload, {}, 0);
        } else {
            Ask(Command::AskPreload);
        }
        return true;
    case Id::TexturePack: // AzaharFrame texlayers: its checkbox, on or off
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.textures.packs.size())) {
            const auto& p = model.mods.textures.packs[static_cast<std::size_t>(t.index)];
            Ask(Command::SelectTexturePack, p.id, p.active ? 0 : 1);
        }
        return true;
    case Id::PackDelete: // "Delete <name>?" first (the service asks)
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.textures.packs.size())) {
            Ask(Command::DeletePack, model.mods.textures.packs[static_cast<std::size_t>(t.index)].id);
        }
        return true;
    case Id::DownloadPacks:
    case Id::UpdateNote: // the snackbar's Update: the player starts it there
        view.textures_page = Menu::TexturesPage::Download;
        mods_scroll();
        Ask(Command::LoadPackDownloads);
        return true;
    case Id::TexturesBack:
        view.textures_page = Menu::TexturesPage::Packs;
        mods_scroll();
        return true;
    // PSXR next-optimize: Azahar's texparts page (a PNG pack's or its optimized copy's: Optimize
    // for Frame), its ui3 rows and the snackbar's Optimize (menu_panel.cpp 3426-3456)
    case Id::PackCustomize:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.textures.packs.size())) {
            view.textures_page = Menu::TexturesPage::Parts;
            mods_scroll();
            Ask(Command::OpenTextureParts, model.mods.textures.packs[static_cast<std::size_t>(t.index)].id);
        }
        return true;
    case Id::PartsBack:
        view.textures_page = Menu::TexturesPage::Packs;
        mods_scroll();
        return true;
    case Id::OptimizePack:
        Ask(Command::OptimizePack, model.mods.textures.parts.pack_id);
        return true;
    case Id::OptimizeStop:
        Ask(Command::OptimizeStop, model.mods.textures.parts.pack_id);
        return true;
    case Id::UseOriginal:
        Ask(Command::UseOriginalPack, model.mods.textures.parts.pack_id);
        return true;
    case Id::RemoveOriginal:
        Ask(Command::RemoveOriginalPack, model.mods.textures.parts.pack_id);
        return true;
    // Azahar's texparts: the page's rows (menu_panel.cpp 3457-3472)
    case Id::PartsAllOn:
    case Id::PartsAllOff:
        Ask(Command::TexturePartsAll, {}, t.id == Id::PartsAllOn ? 1 : 0);
        return true;
    case Id::TexturePart:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.textures.parts.rows.size())) {
            Ask(Command::TexturePart, {}, t.index);
        }
        return true;
    case Id::PartUp:
    case Id::PartDown:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.textures.parts.rows.size())) {
            Ask(Command::MoveTexturePart, t.id == Id::PartUp ? "up" : "down", t.index);
        }
        return true;
    // Azahar's texlayers: Enabled Textures
    case Id::TextureLayer:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.textures.layers.size())) {
            Ask(Command::TextureLayer, {}, t.index);
        }
        return true;
    case Id::LayerUp:
    case Id::LayerDown:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.textures.layers.size())) {
            Ask(Command::MoveTextureLayer, t.id == Id::LayerUp ? "up" : "down", t.index);
        }
        return true;
    case Id::OptimizeNudge:
        if (!model.mods.textures.nudge_pack.empty()) {
            view.textures_page = Menu::TexturesPage::Parts;
            mods_scroll();
            Ask(Command::OpenTextureParts, model.mods.textures.nudge_pack);
        }
        return true;
    case Id::PackDownload:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.textures.downloads.size())) {
            const auto& o = model.mods.textures.downloads[static_cast<std::size_t>(t.index)];
            if (o.mismatch || o.unscanned) { // AzaharFrame compat: "This May Not Work" first
                view.confirm = {Id::PackDownload, t.index, o.id};
                return true;
            }
            Ask(Command::DownloadPack, o.id);
        }
        return true;
    case Id::PackCancel:
        Ask(Command::CancelPackDownload);
        return true;
    case Id::ModCancel: // AzaharFrame integ3
        Ask(Command::CancelModInstall);
        return true;
    case Id::PackLink: // "Open <host>?" first
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.textures.downloads.size())) {
            const std::string& url =
                model.mods.textures.downloads[static_cast<std::size_t>(t.index)].url;
            if (!Menu::LinkText(url).empty()) {
                view.open_link = url;
            }
        }
        return true;
    case Id::RestartGame:
        if (g_caps.reload && !model.games.running.empty()) {
            // a disc patch is written between two runs: the game starts again from its file
            events->push_back({Action::PlayGame, 0, model.games.running, {}});
        } else {
            events->push_back({Action::Restart, 0, {}, {}});
        }
        return true;
    case Id::TurnBackOn: // the "Turned Off" snackbar's
        Ask(Command::TurnBackOn, {}, 1);
        return true;
    case Id::InstallMods:
        view.mods_page = Menu::ModsPage::Install;
        mods_scroll();
        Ask(Command::LoadModCatalog);
        return true;
    case Id::ModsBack:
        view.mods_page = Menu::ModsPage::Loaded;
        mods_scroll();
        return true;
    case Id::Mod:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.mods.loaded.size())) {
            const auto& row = model.mods.mods.loaded[static_cast<std::size_t>(t.index)];
            Ask(Command::SetModActive, row.id, row.active ? 0 : 1);
        }
        return true;
    case Id::ModRemove:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.mods.loaded.size())) {
            Ask(Command::RemoveMod, model.mods.mods.loaded[static_cast<std::size_t>(t.index)].id);
        }
        return true;
    case Id::ModInstall:
        if (t.index >= 0 && t.index < static_cast<int>(model.mods.mods.available.size())) {
            const auto& o = model.mods.mods.available[static_cast<std::size_t>(t.index)];
            if (o.mismatch || o.unscanned) { // AzaharFrame compat: "This May Not Work" first
                view.confirm = {Id::ModInstall, t.index, o.id};
                return true;
            }
            Ask(Command::InstallMod, o.id);
        }
        return true;
    case Id::ModLink: { // "Open GitHub?" first
        const auto& mm = model.mods.mods;
        const bool install = view.mods_page == Menu::ModsPage::Install;
        const std::size_t n = install ? mm.available.size() : mm.loaded.size();
        if (t.index >= 0 && static_cast<std::size_t>(t.index) < n) {
            const std::string& url = install ? mm.available[static_cast<std::size_t>(t.index)].url
                                             : mm.loaded[static_cast<std::size_t>(t.index)].url;
            if (!Menu::LinkText(url).empty()) {
                view.open_link = url;
            }
        }
        return true;
    }
    case Id::DialogConfirm:
    case Id::DialogCancel: {
        // PSXR next-files: Install from Zip's question (Replace), over its page
        if (ZipShown(model, view) && model.mods.zip.dialog.kind != Menu::ModsDialogKind::None) {
            Ask(Command::ZipDialog, {}, t.id == Id::DialogConfirm ? 1 : 0);
            return true;
        }
        if (view.tab != Menu::Tab::Mods) {
            return false;
        }
        // AzaharFrame compat: "This May Not Work": Install Anyway, Download Anyway, Turn On Anyway
        // (the model's own question, drawn first, is answered first)
        if (view.confirm.id != Id::None) {
            const Menu::MenuView::Confirm c = std::exchange(view.confirm, {});
            const bool own = (view.mods_segment == Menu::ModsSegment::Textures
                                  ? model.mods.textures.dialog
                                  : model.mods.mods.dialog)
                                 .kind != Menu::ModsDialogKind::None;
            Menu::MenuView v = view;
            v.confirm = c;
            if (!own && Menu::CompatConfirmDialog(model, v).kind != Menu::ModsDialogKind::None) {
                if (t.id == Id::DialogConfirm) {
                    const int allowed = Menu::CompatConfirmFlags(model, v);
                    if (c.id == Id::ModInstall) {
                        Ask(Command::InstallMod, c.key, allowed);
                    } else if (c.id == Id::PackDownload) {
                        Ask(Command::DownloadPack, c.key, allowed);
                    } else if (c.id == Id::Cheat) {
                        Ask(Command::ToggleCheat, {}, c.index);
                    }
                    VR_LOG_INFO("menu: %s anyway", c.key.c_str());
                }
                return true;
            }
            if (!own) {
                return true; // the row went: nothing to answer
            }
            view.confirm = c; // after the model's question
        }
        // The segment's own dialog (the service's), else the link's (the view's).
        const bool textures = view.mods_segment == Menu::ModsSegment::Textures;
        const auto& dialog = textures ? model.mods.textures.dialog : model.mods.mods.dialog;
        const bool yes = t.id == Id::DialogConfirm;
        if (dialog.kind == Menu::ModsDialogKind::None && !view.open_link.empty()) {
            const std::string url = std::exchange(view.open_link, {});
            if (yes) {
                Ask(Command::OpenUrl, url);
            }
        } else {
            Ask(textures ? Command::TexturesDialog : Command::ModsDialog, {}, yes ? 1 : 0);
        }
        return true;
    }
    default:
        return false;
    }
}

// MenuPanel::Frame's B (menu_panel.cpp 4514-4560), the Mods tab's part: its dialog (Cancel), then
// Install Mods or Download Packs (back).
Target ModsBack(const Menu::MenuModel& model, const Menu::MenuView& view) {
    if (view.open_menu != Id::None) {
        return {};
    }
    // PSXR next-files: Install from Zip's page over the segment it came from (or Graphics): its
    // question's Cancel, else back (the service keeps a page that is working)
    if (ZipShown(model, view)) {
        return model.mods.zip.dialog.kind != Menu::ModsDialogKind::None ? Target{Id::DialogCancel}
                                                                       : Target{Id::ZipBack};
    }
    if (view.tab != Menu::Tab::Mods) {
        return {};
    }
    const bool mods_shown = view.mods_segment == Menu::ModsSegment::Mods;
    const bool textures_shown = view.mods_segment == Menu::ModsSegment::Textures;
    if (Menu::CompatConfirmDialog(model, view).kind != Menu::ModsDialogKind::None) {
        return {Id::DialogCancel}; // AzaharFrame compat: "This May Not Work"
    }
    if (mods_shown &&
        (model.mods.mods.dialog.kind != Menu::ModsDialogKind::None || !view.open_link.empty())) {
        return {Id::DialogCancel};
    }
    if (textures_shown && (model.mods.textures.dialog.kind != Menu::ModsDialogKind::None ||
                           !view.open_link.empty())) {
        return {Id::DialogCancel};
    }
    if (mods_shown && view.mods_page == Menu::ModsPage::Install) {
        return {Id::ModsBack};
    }
    if (textures_shown && view.textures_page == Menu::TexturesPage::Download) {
        return {Id::TexturesBack};
    }
    if (textures_shown && view.textures_page == Menu::TexturesPage::Parts) {
        return {Id::PartsBack}; // PSXR next-optimize: Azahar's texparts
    }
    return {};
}

} // namespace PSXR::VR::SharedMenu
