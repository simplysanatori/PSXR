// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online: the VR menu's Online tab (Boto VR's AddOnline and AddRomMPage, VrMenu.cpp
// 9c1a1418ce, its words and places) in the shared menu's host tab (vr_shared 0110): SteamGridDB's
// key, the RomM server, its sign-in and its games; over them RetroAchievements' account, its rows
// (Boto's MakeOnlineRows) and the running game's list. What it shows and does is the sessions'
// (vr/online, vr/achievements), which the Qt pages use too. XR thread; nothing here waits for a
// server.

#pragma once

#include <memory>
#include <string>

#include "frame_xr/menu/tab_menu.h"
#include "vr/achievements/achievements.h"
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
        // RetroAchievements
        Account = 60,
        AchievementsOn,
        Hardcore,
        PopUps,
        UnlockSound,
        ShowList,
        Label = 100,
        AchievementFirst = 1000, ///< the running game's list
    };
    enum class On { First, Games, Achievements };

    /// Each frame after BuildModel: the tab, while the session runs (it is not there without it),
    /// and its page when `shown`.
    void Fill(Menu::MenuModel& model, bool shown);
    /// Its items, and the rail's button (its first page again). True: taken.
    bool Click(Menu::Target t);
    bool OnGames() const { return on == On::Games; }
    On Showing() const { return on; }
    bool GoBack(); ///< B: true from the games or the achievements to the first page
    /// Test aid (PSXR_MENU_PLACES): an item's name, and a key for what the page shows.
    std::string PlaceName(int item) const;
    std::string PageKey() const;

private:
    struct Shown {
        bool has_key = false;
        On on = On::First;
        Online::RomM::View romm;
        /// Null: no session, no rows. The same one until something in it changes.
        std::shared_ptr<const Achievements::View> achievements;
        bool hardcore = false, pop_ups = false, sound = false, has_sound = false; ///< the switches
        bool operator==(const Shown&) const = default;
    };
    class Page;

    Shown now;
    On on = On::First;
    bool was_signed_in = false;
    std::shared_ptr<const Menu::HostPage> page;
};

} // namespace PSXR::VR::SharedMenu
