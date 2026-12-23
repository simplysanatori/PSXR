// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online: the VR menu's Online tab (Boto VR's AddOnline and AddRomMPage, VrMenu.cpp
// 9c1a1418ce, its words and places) in the shared menu's host tab (vr_shared 0110): SteamGridDB's
// key, the RomM server, its sign-in and its games. What it shows and does is the session's
// (vr/online), which the Qt page uses too. XR thread; nothing here waits for a server.

#pragma once

#include <memory>
#include <string>

#include "frame_xr/menu/tab_menu.h"
#include "vr/online/romm_session.h"

namespace PSXR::VR::SharedMenu {

namespace Menu = FrameXr::Menu;

class OnlinePage {
public:
    /// The page's items: Target{Id::HostItem, one of these}; +kLabel the row's label (its tooltip).
    enum Item : int {
        Back = 0,
        CoverKey,
        Server,
        Games,
        SignIn,
        SignOut,
        Search,
        Previous,
        Next,
        ConsoleFirst = 10, ///< PS1, PS2, PSP
        RowFirst = 20,     ///< the games of the page
        Label = 100,
    };

    /// Each frame after BuildModel: the tab, while the session runs (it is not there without it),
    /// and its page when `shown`.
    void Fill(Menu::MenuModel& model, bool shown);
    /// Its items, and the rail's button (its first page again). True: taken.
    bool Click(Menu::Target t);
    bool OnGames() const { return games; }
    bool GoBack(); ///< B: true from the games to the first page
    /// Test aid (PSXR_MENU_PLACES): an item's name, and a key for what the page shows.
    std::string PlaceName(int item) const;
    std::string PageKey() const;

private:
    struct Shown {
        bool has_key = false;
        bool games = false;
        Online::RomM::View romm;
        bool operator==(const Shown&) const = default;
    };
    class Page;

    Shown now;
    bool games = false; ///< the RomM page, not the first
    bool was_signed_in = false;
    std::shared_ptr<const Menu::HostPage> page;
};

} // namespace PSXR::VR::SharedMenu
