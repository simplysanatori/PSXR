// SPDX-FileCopyrightText: 2026 Boto VR contributors, PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_online.h"

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

#include "frame_xr/menu/md3_fonts.h"
#include "vr/log.h"
#include "vr/achievements/achievement_words.h"
#include "vr/online/key_files.h"
#include "vr/online/online_words.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"
#include "vr/shared_menu/menu_keyboard.h"

namespace PSXR::VR::SharedMenu {

namespace RomM = Online::RomM;
namespace Words = Online::Words;
namespace Ach = Achievements;
namespace AchWords = Achievements::Words;
using Menu::ButtonStyle;
using Menu::Kit;
using Menu::Rect;
using Menu::State;
using Menu::Type;
namespace Sym = Menu::Icon;
namespace Tok = Menu::Tok;

namespace {

constexpr float kPad = 24.0f;
constexpr float kButtonW = 144.0f;
constexpr float kButtonH = 48.0f;
constexpr float kGameH = 62.0f;
constexpr float kAchievementH = 64.0f;
constexpr float kSwitchW = 52.0f; ///< the Settings tab's
constexpr float kListTop = 64.0f; ///< under the pane's top: the page's title stays, the rest scrolls
constexpr int kConsoles = RomM::ConsoleCount;

/// The game keyboard over the menu, as the Games tab's Search.
void Ask(const char* hint, const char* yes, int max, bool address, bool secret,
         std::function<void(const std::string&)> take) {
    Swkbd::Spec spec;
    spec.hint = hint;
    spec.max_length = max;
    spec.secret = secret;
    spec.no_capital = address || secret;
    spec.buttons = {{Words::kCancel, 0, false}, {yes, 1, true}};
    spec.over_menu = true;
    OpenGameKeyboard(std::move(spec), [take = std::move(take)](const SwkbdOutcome& o) {
        if (o.shown && o.button == 1 && !Online::Trimmed(o.text).empty()) {
            take(o.text);
        }
    });
}

/// Why a RetroAchievements row can't be used now ("" it can).
std::string AchievementsLock(int item, const Ach::View& v) {
    if (item == OnlinePage::ShowList) {
        return v.user.empty() ? AchWords::kSignInFirst : !v.enabled ? AchWords::kTurnOnFirst
               : !v.playing   ? AchWords::kNoGameTip
                              : "";
    }
    if (item == OnlinePage::AchievementsOn) {
        return v.user.empty() ? AchWords::kSignInFirst : "";
    }
    if (item == OnlinePage::Hardcore || item == OnlinePage::PopUps || item == OnlinePage::UnlockSound) {
        return v.user.empty() ? AchWords::kSignInFirst : !v.enabled ? AchWords::kTurnOnFirst : "";
    }
    return {};
}

} // namespace

class OnlinePage::Page final : public Menu::HostPage {
public:
    explicit Page(Shown shown) : s{std::move(shown)} {
        label = Words::kOnline;
        icon = Sym::kCloudDownload;
        list_top = kListTop;
        if (s.on == On::First) {
            list_h = Menu::kRowH * static_cast<float>((s.achievements ? 6 + s.has_sound : 0) + 5);
        } else if (s.on == On::Achievements) {
            list_top = 116.0f;
            list_row_h = kAchievementH;
            list_h = kAchievementH * static_cast<float>(s.achievements->list.size());
        }
    }

    void Draw(Kit& kit, const Menu::MenuView& view, const Rect& pane, const Hit& hit) const override {
        const Rect c{pane.x0 + kPad, pane.y0 + kPad, pane.x1 - kPad, pane.y1 - kPad};
        const auto state = [&view](int item, bool enabled = true) {
            const Menu::Target t{Menu::Id::HostItem, item};
            return !enabled             ? State::Disabled
                   : view.pressed == t  ? State::Pressed
                   : view.hover == t    ? State::Hover
                                        : State::Rest;
        };
        if (s.on == On::First) {
            kit.Text(c.x0, c.y0 + 28.0f, Type::Headline, Tok::kOnSurface, Words::kOnline);
            return;
        }
        const auto button = [&](const Rect& r, int item, const char* text, bool enabled = true,
                                ButtonStyle style = ButtonStyle::Tonal) {
            kit.Button(r, style, 0, text, state(item, enabled));
            hit(r, item);
        };
        const auto symbol = [&](const Rect& r, int item, char32_t what, bool enabled = true) {
            const uint32_t ink = Tok::kOnSurfaceVariant;
            kit.StateLayer(r, r.H() * 0.5f, ink, state(item, enabled));
            kit.Icon(r.Cx(), r.Cy(), 24.0f, what, false, ink, enabled ? 1.0f : 0.38f);
            hit(r, item);
        };
        symbol({c.x0 - 4.0f, c.y0, c.x0 + 44.0f, c.y0 + kButtonH}, Back, Sym::kArrowBack);
        const float left = c.x0 + 56.0f;
        if (s.on == On::Achievements) {
            const Ach::View& a = *s.achievements;
            kit.TextMid(left, c.y0 + 24.0f, Type::Headline, Tok::kOnSurface,
                        kit.Fit(Type::Headline, a.game.empty() ? AchWords::kAchievements : a.game,
                                c.x1 - left));
            const std::string line = a.list.empty() ? AchWords::NoList(a) : AchWords::Summary(a);
            kit.TextMid(c.x0, c.y0 + 70.0f, Type::Value, Tok::kOnSurfaceVariant, line);
            if (a.hardcore) {
                kit.TextMid(c.x1, c.y0 + 70.0f, Type::Value, Tok::kPrimary, AchWords::kHardcore, 2);
            }
            return;
        }
        const RomM::View& v = s.romm;
        if (!v.signed_in) {
            kit.TextMid(left, c.y0 + 24.0f, Type::Headline, Tok::kOnSurface, Words::kSignInTitle);
            button({c.x1 - kButtonW, c.y0, c.x1, c.y0 + kButtonH}, SignIn,
                   v.connecting ? Words::kCancel : Words::kSignIn, true,
                   v.connecting ? ButtonStyle::Tonal : ButtonStyle::Filled);
            const float y = c.y0 + 76.0f;
            const auto line = [&](float at, const char* name, const std::string& value) {
                kit.TextMid(c.x0, at + 24.0f, Type::Body, Tok::kOnSurface, name);
                kit.TextMid(c.x1, at + 24.0f, Type::Value, Tok::kPrimary,
                            kit.Fit(Type::Value, value, c.W() - 140.0f), 2);
            };
            if (!v.code.empty()) {
                line(y, Words::kAddress, v.code_address);
                line(y + 56.0f, Words::kCode, v.code);
            } else if (v.connecting) {
                line(y, Words::kConnecting, v.server);
            }
            return;
        }
        const std::vector<std::string> consoles(std::begin(RomM::kConsoleNames), std::end(RomM::kConsoleNames));
        const Rect chooser{left, c.y0, left + 264.0f, c.y0 + kButtonH};
        const auto on_console = [](const Menu::Target& t) {
            const bool is = t.id == Menu::Id::HostItem && t.index >= ConsoleFirst &&
                            t.index < ConsoleFirst + kConsoles;
            return is ? t.index - ConsoleFirst : -1;
        };
        kit.Segmented(chooser, consoles, v.console, on_console(view.hover), on_console(view.pressed));
        const std::vector<float> edges = kit.SegmentEdges(chooser, consoles);
        for (int i = 0; i < RomM::ConsoleCount; i++) {
            const auto n = static_cast<std::size_t>(i);
            hit({edges[n], chooser.y0, edges[n + 1], chooser.y1}, ConsoleFirst + i);
        }
        const Rect out{c.x1 - 120.0f, c.y0, c.x1, c.y0 + kButtonH};
        button(out, SignOut, Words::kSignOut);
        button({chooser.x1 + 12.0f, c.y0, out.x0 - 12.0f, c.y0 + kButtonH}, Search,
               v.search.empty() ? Words::kSearch : Words::kClearSearch, true,
               v.search.empty() ? ButtonStyle::Tonal : ButtonStyle::Filled);

        const float top = c.y0 + 60.0f;
        const float foot = pane.y1 - 16.0f - kButtonH;
        if (v.games.empty()) {
            kit.TextMid(c.x0, top + 24.0f, Type::Body, Tok::kOnSurface, Words::NoGames(v));
        }
        for (std::size_t i = 0; i < v.games.size(); i++) {
            const Words::GameLine line = Words::LineFor(v, static_cast<int>(i));
            const int item = RowFirst + static_cast<int>(i);
            const float y = top + kGameH * static_cast<float>(i);
            const Rect r{c.x0 - 12.0f, y, c.x1 + 8.0f, y + kGameH - 2.0f};
            const float strength = line.enabled ? 1.0f : 0.38f;
            kit.StateLayer(r, 12.0f, Tok::kOnSurface, state(item, line.enabled));
            const char32_t what = line.what == Words::GameLine::What::Stop      ? Sym::kClose
                                  : line.what == Words::GameLine::What::Present ? Sym::kCheck
                                  : line.what == Words::GameLine::What::No      ? Sym::kInfo
                                                                                : Sym::kDownload;
            kit.Icon(c.x1 - 16.0f, r.Cy(), 24.0f, what, false, Tok::kOnSurfaceVariant, strength);
            const float w = kit.TextMid(c.x1 - 44.0f, r.Cy(), Type::Value, Tok::kOnSurfaceVariant,
                                        line.value, 2, strength);
            kit.TextMid(c.x0, r.Cy(), Type::Body, Tok::kOnSurface,
                        kit.Fit(Type::Body, v.games[i].name, c.W() - 44.0f - w - 24.0f), 0, strength);
            hit(r, item);
        }
        if (v.Pages() > 1) {
            symbol({c.x1 - 48.0f, foot, c.x1, foot + kButtonH}, Next, Sym::kChevronRight,
                   v.page + 1 < v.Pages());
            kit.TextMid(c.x1 - 100.0f, foot + 24.0f, Type::Value, Tok::kOnSurfaceVariant,
                        Words::PageText(v), 1);
            symbol({c.x1 - 200.0f, foot, c.x1 - 152.0f, foot + kButtonH}, Previous, Sym::kArrowBack,
                   v.page > 0);
        }
    }

    void DrawList(Kit& kit, const Menu::MenuView& view, const Rect& list, float scroll,
                  const Hit& hit) const override {
        const auto state = [&view](int item, bool enabled = true) {
            const Menu::Target t{Menu::Id::HostItem, item};
            return !enabled             ? State::Disabled
                   : view.pressed == t  ? State::Pressed
                   : view.hover == t    ? State::Hover
                                        : State::Rest;
        };
        const float x0 = list.x0 + kPad, x1 = list.x1 - kPad;
        if (s.on == On::First) {
            DrawFirst(kit, x0, x1, list.y0 - scroll, state, hit);
            return;
        }
        for (std::size_t i = 0; i < s.achievements->list.size(); i++) {
            const Ach::Achievement& a = s.achievements->list[i];
            const float y = list.y0 - scroll + kAchievementH * static_cast<float>(i);
            if (y + kAchievementH <= list.y0 || y >= list.y1) {
                continue;
            }
            const int item = AchievementFirst + static_cast<int>(i);
            const Rect r{x0 - 12.0f, y, x1 + 8.0f, y + kAchievementH - 2.0f};
            const float strength = a.unsupported ? 0.38f : 1.0f;
            kit.StateLayer(r, 12.0f, Tok::kOnSurface, state(item));
            if (a.unlocked) {
                kit.Icon(x1 - 12.0f, r.Cy(), 24.0f, Sym::kCheck, false, Tok::kPrimary);
            }
            const std::string points = AchWords::Points(static_cast<int>(a.points));
            const float w = kit.TextMid(x1 - 36.0f, r.Cy(), Type::Value,
                                        a.unlocked ? Tok::kPrimary : Tok::kOnSurfaceVariant,
                                        a.progress.empty() ? points : a.progress + ", " + points, 2,
                                        strength);
            const float room = x1 - 36.0f - w - 16.0f - x0;
            kit.TextMid(x0, r.Cy() - 11.0f, Type::Body, Tok::kOnSurface,
                        kit.Fit(Type::Body, a.title, room), 0, strength);
            kit.TextMid(x0, r.Cy() + 13.0f, Type::Tooltip, Tok::kOnSurfaceVariant,
                        kit.Fit(Type::Tooltip, a.description, room), 0, strength);
            hit(r, item);
        }
    }

    std::string Tip(int item) const override {
        const RomM::View& v = s.romm;
        if (item >= AchievementFirst) { // the whole of what the row may have cut
            const auto i = static_cast<std::size_t>(item - AchievementFirst);
            if (!s.achievements || i >= s.achievements->list.size()) {
                return {};
            }
            const Ach::Achievement& a = s.achievements->list[i];
            return a.unsupported ? AchWords::kUnsupported : a.description;
        }
        if (s.achievements && item % Label >= Account && item % Label <= ShowList) {
            const Ach::View& a = *s.achievements;
            if (std::string why = AchievementsLock(item % Label, a); !why.empty()) {
                return why;
            }
            switch (item % Label) {
            case Account:
                return a.user.empty() ? AchWords::kAccountTip : AchWords::SignedInAs(a);
            case AchievementsOn:
                return AchWords::kAchievementsTip;
            case Hardcore:
                return s.hardcore && a.playing && !a.hardcore && !a.list.empty() ? AchWords::kHardcoreNextTip
                                                                                 : AchWords::kHardcoreTip;
            case PopUps:
                return AchWords::kPopUpsTip;
            case UnlockSound:
                return AchWords::kUnlockSoundTip;
            default:
                return AchWords::kListTip;
            }
        }
        switch (item % Label) {
        case CoverKey:
            return Words::kCoverKeyTip;
        case Server:
            return v.server.empty() ? std::string(Words::kServerTip) : v.server + ".";
        case Games:
            return v.server.empty() ? Words::kNoServerTip : Words::kGamesTip;
        case Search:
            return v.search.empty() || s.on != On::Games ? std::string{} : Words::SearchedFor(v.search);
        default:
            break;
        }
        if (item >= RowFirst && item < RowFirst + static_cast<int>(v.games.size())) {
            return Words::LineFor(v, item - RowFirst).tip;
        }
        return {};
    }

private:
    template <typename StateFor>
    void DrawFirst(Kit& kit, float x0, float x1, float y, const StateFor& state, const Hit& hit) const {
        bool line = false; // over every header but the first
        const auto header = [&](const char* text) {
            if (line) {
                kit.Line(x0, y + 20.0f, x1, y + 20.0f, 1.0f, Tok::kOutlineVariant);
            }
            line = true;
            kit.TextSized(x0, y + 58.0f, 14.0f, true, Tok::kPrimary, text);
            y += Menu::kRowH;
        };
        const auto label = [&](int item, const char* name, float control_w, bool enabled) {
            kit.TextMid(x0, y + Menu::kRowH * 0.5f, Type::Body, Tok::kOnSurface, name, 0, enabled ? 1.0f : 0.38f);
            hit({x0, y, x1 - control_w - 12.0f, y + Menu::kRowH}, item + Label);
        };
        const auto row = [&](int item, const char* name, const char* value, bool enabled = true) {
            const float cy = y + Menu::kRowH * 0.5f;
            label(item, name, kButtonW, enabled);
            const Rect r{x1 - kButtonW, cy - kButtonH * 0.5f, x1, cy + kButtonH * 0.5f};
            kit.Button(r, ButtonStyle::Tonal, 0, value, state(item, enabled));
            hit(r, item);
            y += Menu::kRowH;
        };
        const RomM::View& v = s.romm;
        if (s.achievements) {
            const Ach::View& a = *s.achievements;
            const auto open = [&a](int item) { return AchievementsLock(item, a).empty(); };
            const auto toggle = [&](int item, const char* name, bool on) {
                label(item, name, kSwitchW, open(item));
                const Rect r{x1 - kSwitchW, y, x1, y + Menu::kRowH};
                kit.Switch(r, on, state(item, open(item)));
                hit(r, item);
                y += Menu::kRowH;
            };
            header(AchWords::kHeader);
            row(Account, AchWords::kAccount,
                a.signing_in     ? AchWords::kSigningIn
                : a.user.empty() ? AchWords::kSignIn
                                 : AchWords::kSignOut,
                !a.signing_in);
            toggle(AchievementsOn, AchWords::kAchievements, a.enabled);
            toggle(Hardcore, AchWords::kHardcore, s.hardcore);
            toggle(PopUps, AchWords::kPopUps, s.pop_ups);
            if (s.has_sound) {
                toggle(UnlockSound, AchWords::kUnlockSound, s.sound);
            }
            row(ShowList, AchWords::kList, AchWords::kShow, open(ShowList));
        }
        header(Words::kGameCovers);
        row(CoverKey, Words::kCoverKey, s.has_key ? Words::kRemove : Words::kAdd);
        header(Words::kRomM);
        row(Server, Words::kServer, v.server.empty() ? Words::kAdd : Words::kRemove);
        row(Games, Words::kGames, v.signed_in ? Words::kBrowse : Words::kSignIn, !v.server.empty());
    }

    Shown s;
};

namespace {
void Toggle(int item, const char* key, bool otherwise) {
    SettingsStore* settings = Ach::Settings();
    if (settings && AchievementsLock(item, *Ach::GetView()).empty()) {
        settings->Set(key, !settings->GetBool(key, otherwise));
    }
}
} // namespace

void OnlinePage::Fill(Menu::MenuModel& model, bool shown) {
    if (!RomM::Running()) {
        page = nullptr;
        model.host_page = nullptr;
        return;
    }
    if (shown || !page) {
        Shown next{.has_key = !Online::SteamGridDbKey().empty(), .on = on, .romm = RomM::GetView()};
        if (const SettingsStore* settings = Ach::Settings()) {
            next.achievements = Ach::GetView();
            next.hardcore = settings->GetBool(Keys::kAchievementsHardcore, false);
            next.pop_ups = settings->GetBool(Keys::kAchievementPopUps, Keys::kAchievementPopUpsDefault);
            next.sound = settings->GetBool(Keys::kAchievementSound, Keys::kAchievementSoundDefault);
            next.has_sound = Ach::HasUnlockSound();
        }
        if (on == On::Achievements && (!next.achievements || !next.achievements->playing)) {
            on = next.on = On::First; // the game ended
        }
        // Signed in with the page open: its games.
        if (shown && on == On::Games && next.romm.signed_in && !was_signed_in) {
            RomM::Browse(next.romm.console, 0, {});
            next.romm = RomM::GetView();
        }
        was_signed_in = next.romm.signed_in;
        // (A toast's text is not on the page.)
        next.romm.message.clear();
        next.romm.messages = 0;
        if (!page || !(next == now)) {
            now = std::move(next);
            page = std::make_shared<Page>(now);
        }
    }
    model.host_page = page;
}

bool OnlinePage::GoBack() {
    return std::exchange(on, On::First) != On::First;
}

bool OnlinePage::Click(Menu::Target t) {
    if (t.id == Menu::Id::TabButton && t.index == static_cast<int>(Menu::Tab::Host)) {
        on = On::First;
        return false; // the rail's own work goes on
    }
    if (t.id != Menu::Id::HostItem) {
        return false;
    }
    const RomM::View v = RomM::GetView();
    switch (t.index) {
    case Back:
        on = On::First;
        break;
    case Account: {
        const auto a = Ach::GetView();
        if (a->signing_in) {
            break;
        }
        if (!a->user.empty()) {
            Ach::SignOut();
            break;
        }
        Ask(AchWords::kUserName, AchWords::kNext, 64, true, false, [](const std::string& name) {
            Ask(AchWords::kPassword, AchWords::kSignIn, 256, false, true, [user = std::string(Online::Trimmed(name))](
                                                                              const std::string& password) {
                Ach::SignIn(user, password);
            });
        });
        break;
    }
    case AchievementsOn:
        Toggle(t.index, Keys::kAchievements, Keys::kAchievementsDefault);
        break;
    case Hardcore:
        Toggle(t.index, Keys::kAchievementsHardcore, false);
        break;
    case PopUps:
        Toggle(t.index, Keys::kAchievementPopUps, Keys::kAchievementPopUpsDefault);
        break;
    case UnlockSound:
        Toggle(t.index, Keys::kAchievementSound, Keys::kAchievementSoundDefault);
        break;
    case ShowList:
        if (AchievementsLock(ShowList, *Ach::GetView()).empty()) {
            on = On::Achievements;
        }
        break;
    case CoverKey:
        if (Online::SteamGridDbKey().empty()) {
            Ask(Words::kCoverKey, Words::kDone, 256, false, true, [](const std::string& text) { RomM::AddCoverKey(text); });
        } else {
            Online::SetSteamGridDbKey({});
        }
        break;
    case Server:
        if (v.server.empty()) {
            Ask(Words::kServerAddress, Words::kDone, 200, true, false, [](const std::string& text) { RomM::SetServer(text); });
        } else {
            RomM::SetServer({});
        }
        break;
    case Games:
        if (v.server.empty()) {
            break;
        }
        on = On::Games;
        was_signed_in = v.signed_in;
        if (v.signed_in) {
            RomM::Browse(v.console, 0, {});
        } else if (!v.connecting) {
            RomM::ToggleSignIn();
        }
        break;
    case SignIn:
        RomM::ToggleSignIn();
        break;
    case SignOut:
        RomM::SignOut();
        on = On::First;
        break;
    case Search:
        // Pressed again, it is all of them.
        if (v.search.empty()) {
            Ask(Words::kSearchRomM, Words::kSearch, 60, false, false, [](const std::string& text) {
                RomM::Browse(RomM::GetView().console, 0, std::string(Online::Trimmed(text)));
            });
        } else {
            RomM::Browse(v.console, 0, {});
        }
        break;
    case Previous:
    case Next: {
        const int to = v.page + (t.index == Next ? 1 : -1);
        if (to >= 0 && to < v.Pages()) {
            RomM::Browse(v.console, to, v.search);
        }
        break;
    }
    default:
        if (t.index >= ConsoleFirst && t.index < ConsoleFirst + kConsoles) {
            if (t.index - ConsoleFirst != v.console) {
                RomM::Browse(t.index - ConsoleFirst, 0, v.search);
            }
        } else if (t.index >= RowFirst && t.index < RowFirst + static_cast<int>(now.romm.games.size())) {
            const int i = t.index - RowFirst;
            // The row as it was drawn: the list may be another by now.
            if (i >= static_cast<int>(v.games.size()) || v.games[static_cast<std::size_t>(i)].name !=
                                                             now.romm.games[static_cast<std::size_t>(i)].name) {
                break;
            }
            if (i == v.downloading) {
                RomM::CancelDownload();
            } else {
                RomM::Download(i);
            }
        }
        break;
    }
    return true;
}

std::string OnlinePage::PlaceName(int item) const {
    if (item >= AchievementFirst) {
        const auto i = static_cast<std::size_t>(item - AchievementFirst);
        if (!now.achievements || i >= now.achievements->list.size()) {
            return {};
        }
        const Ach::Achievement& a = now.achievements->list[i];
        return "Achievement: " + a.title + (a.unlocked ? ": unlocked" : ": locked");
    }
    if (item % Label >= Account && item % Label <= ShowList) {
        static constexpr const char* kItems[] = {AchWords::kAccount, AchWords::kAchievements, AchWords::kHardcore,
                                                 AchWords::kPopUps,  AchWords::kUnlockSound,  AchWords::kList};
        return (item >= Label ? "Label " : "") + std::string(kItems[item % Label - Account]);
    }
    const auto n = static_cast<std::size_t>(item >= RowFirst ? item - RowFirst : 0);
    if (item >= RowFirst && item < Label && n < now.romm.games.size()) {
        return "RomM: " + now.romm.games[n].name + ": " + Words::LineFor(now.romm, item - RowFirst).value;
    }
    if (item >= ConsoleFirst && item < ConsoleFirst + kConsoles) {
        return RomM::kConsoleNames[item - ConsoleFirst];
    }
    static constexpr const char* kNames[] = {"Back",     "SteamGridDB Key", "Server",   "RomM Games", "RomM Sign In",
                                             "Sign Out", "Search RomM",     "Previous", "Next"};
    const int plain = item % Label;
    return (item >= Label ? "Label " : "") +
           std::string(plain >= 0 && plain < static_cast<int>(std::size(kNames)) ? kNames[plain] : "");
}

std::string OnlinePage::PageKey() const {
    const RomM::View& v = now.romm;
    std::string ach;
    if (now.achievements) {
        const Ach::View& a = *now.achievements;
        ach = "/a" + std::string(a.signing_in ? "wait" : a.user.empty() ? "out" : "in") + "." +
              std::to_string(a.enabled) + std::to_string(now.hardcore) + std::to_string(now.pop_ups) +
              std::to_string(now.sound) + std::to_string(a.playing) + "." + std::to_string(a.unlocked) + "." +
              std::to_string(a.total);
    }
    return "/o" + std::to_string(static_cast<int>(on)) + "." + (v.connecting ? v.code.empty() ? "wait" : "code" : v.signed_in ? "in" : "out") +
           "." + (v.server.empty() ? "none" : "server") + "." + std::to_string(now.has_key) + "." +
           std::to_string(v.console) + "." + std::to_string(v.page) + "." + (v.loading ? "l" : "") +
           (v.is_downloading ? v.unpacking ? "u" : "d" : "") + std::to_string(v.games.size()) + "." +
           std::to_string(std::count_if(v.games.begin(), v.games.end(), [](const RomM::Game& g) {
               return g.state == RomM::Game::State::Present;
           })) +
           ach;
}

} // namespace PSXR::VR::SharedMenu
