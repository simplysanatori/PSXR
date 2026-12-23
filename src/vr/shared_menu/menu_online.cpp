// SPDX-FileCopyrightText: 2026 Boto VR contributors, PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_online.h"

#include <algorithm>
#include <vector>

#include "frame_xr/menu/md3_fonts.h"
#include "vr/log.h"
#include "vr/online/key_files.h"
#include "vr/online/online_words.h"
#include "vr/shared_menu/menu_keyboard.h"

namespace PSXR::VR::SharedMenu {

namespace RomM = Online::RomM;
namespace Words = Online::Words;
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
constexpr int kConsoles = RomM::ConsoleCount;

/// The game keyboard over the menu, as the Games tab's Search.
void Ask(const char* hint, const char* yes, int max, bool address, bool secret, void (*take)(const std::string&)) {
    Swkbd::Spec spec;
    spec.hint = hint;
    spec.max_length = max;
    spec.secret = secret;
    spec.no_capital = address || secret;
    spec.buttons = {{Words::kCancel, 0, false}, {yes, 1, true}};
    spec.over_menu = true;
    OpenGameKeyboard(std::move(spec), [take](const SwkbdOutcome& o) {
        if (o.shown && o.button == 1 && !Online::Trimmed(o.text).empty()) {
            take(o.text);
        }
    });
}

} // namespace

class OnlinePage::Page final : public Menu::HostPage {
public:
    explicit Page(Shown shown) : s{std::move(shown)} {
        label = Words::kOnline;
        icon = Sym::kCloudDownload;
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
        if (!s.games) {
            DrawFirst(kit, c, button, hit);
            return;
        }
        symbol({c.x0 - 4.0f, c.y0, c.x0 + 44.0f, c.y0 + kButtonH}, Back, Sym::kArrowBack);
        const float left = c.x0 + 56.0f;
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

    std::string Tip(int item) const override {
        const RomM::View& v = s.romm;
        switch (item % Label) {
        case CoverKey:
            return Words::kCoverKeyTip;
        case Server:
            return v.server.empty() ? std::string(Words::kServerTip) : v.server + ".";
        case Games:
            return v.server.empty() ? Words::kNoServerTip : Words::kGamesTip;
        case Search:
            return v.search.empty() || !s.games ? std::string{} : Words::SearchedFor(v.search);
        default:
            break;
        }
        if (item >= RowFirst && item < RowFirst + static_cast<int>(v.games.size())) {
            return Words::LineFor(v, item - RowFirst).tip;
        }
        return {};
    }

private:
    template <typename Button>
    void DrawFirst(Kit& kit, const Rect& c, const Button& button, const Hit& hit) const {
        kit.Text(c.x0, c.y0 + 28.0f, Type::Headline, Tok::kOnSurface, Words::kOnline);
        float y = c.y0 + 40.0f;
        const auto header = [&](const char* text, bool line) {
            if (line) {
                kit.Line(c.x0, y + 20.0f, c.x1, y + 20.0f, 1.0f, Tok::kOutlineVariant);
            }
            kit.TextSized(c.x0, y + 58.0f, 14.0f, true, Tok::kPrimary, text);
            y += Menu::kRowH;
        };
        const auto row = [&](int item, const char* name, const char* value, bool enabled = true) {
            const float cy = y + Menu::kRowH * 0.5f;
            kit.TextMid(c.x0, cy, Type::Body, Tok::kOnSurface, name, 0, enabled ? 1.0f : 0.38f);
            hit({c.x0, y, c.x1 - kButtonW - 12.0f, y + Menu::kRowH}, item + Label);
            button({c.x1 - kButtonW, cy - kButtonH * 0.5f, c.x1, cy + kButtonH * 0.5f}, item, value, enabled);
            y += Menu::kRowH;
        };
        const RomM::View& v = s.romm;
        header(Words::kGameCovers, false);
        row(CoverKey, Words::kCoverKey, s.has_key ? Words::kRemove : Words::kAdd);
        header(Words::kRomM, true);
        row(Server, Words::kServer, v.server.empty() ? Words::kAdd : Words::kRemove);
        row(Games, Words::kGames, v.signed_in ? Words::kBrowse : Words::kSignIn, !v.server.empty());
    }

    Shown s;
};

void OnlinePage::Fill(Menu::MenuModel& model, bool shown) {
    if (!RomM::Running()) {
        page = nullptr;
        model.host_page = nullptr;
        return;
    }
    if (shown || !page) {
        Shown next{.has_key = !Online::SteamGridDbKey().empty(), .games = games, .romm = RomM::GetView()};
        // Signed in with the page open: its games.
        if (shown && games && next.romm.signed_in && !was_signed_in) {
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
    if (!games) {
        return false;
    }
    games = false;
    return true;
}

bool OnlinePage::Click(Menu::Target t) {
    if (t.id == Menu::Id::TabButton && t.index == static_cast<int>(Menu::Tab::Host)) {
        games = false;
        return false; // the rail's own work goes on
    }
    if (t.id != Menu::Id::HostItem) {
        return false;
    }
    const RomM::View v = RomM::GetView();
    switch (t.index) {
    case Back:
        games = false;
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
        games = true;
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
        games = false;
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
    return "/o" + std::to_string(games) + "." + (v.connecting ? v.code.empty() ? "wait" : "code" : v.signed_in ? "in" : "out") +
           "." + (v.server.empty() ? "none" : "server") + "." + std::to_string(now.has_key) + "." +
           std::to_string(v.console) + "." + std::to_string(v.page) + "." + (v.loading ? "l" : "") +
           (v.is_downloading ? v.unpacking ? "u" : "d" : "") + std::to_string(v.games.size()) + "." +
           std::to_string(std::count_if(v.games.begin(), v.games.end(), [](const RomM::Game& g) {
               return g.state == RomM::Game::State::Present;
           }));
}

} // namespace PSXR::VR::SharedMenu
