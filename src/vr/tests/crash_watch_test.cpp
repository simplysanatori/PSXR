// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Turn Back On: when a mod or pack counts as the one that closed the game (vr/mods/crash_watch.h).

#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "vr/mods/crash_watch.h"

using PSXR::VR::Mods::CrashWatch;
using Item = CrashWatch::Item;

namespace {

const std::string kKey = "SLUS-21207";
const Item kMod{Item::Kind::Mod, "wide", "Widescreen"};
const Item kPack{Item::Kind::Pack, "/packs/hd", "HD Textures"};

struct Dir {
    std::string path;
    Dir() {
        static int n = 0;
        path = (std::filesystem::temp_directory_path() /
                ("psxr-crash-watch-" + std::to_string(::getpid()) + "-" + std::to_string(n++)))
                   .string();
    }
    ~Dir() { std::filesystem::remove_all(path); }
};

/// The app starting again: a new watch over the same files.
struct App : CrashWatch {
    explicit App(const Dir& d) { SetDir(d.path); }
    void Run(int seconds) {
        for (int i = 0; i < seconds; i++) {
            Frame();
            Tick(1.0);
        }
    }
};

} // namespace

TEST_CASE("Crash watch: a mod on when the process dies is handed over once", "[crash]") {
    Dir d;
    {
        App a{d};
        a.Started("PS2", kKey, {}, false);
        a.TurnedOn("PS2", kKey, kMod, true); // PSXR's codes reach the running game
        REQUIRE(a.Watching());
        a.Run(20);
    } // no Stopped: it was killed
    App b{d};
    REQUIRE(b.Crashed("PS1", kKey).empty()); // another console's game
    REQUIRE(b.Crashed("PS2", kKey) == std::vector<Item>{kMod});
    REQUIRE(b.Crashed("PS2", kKey).empty());
    REQUIRE_FALSE(b.HasNew("PS2", kKey, Item::Kind::Mod));
}

TEST_CASE("Crash watch: a clean stop, or 60 s of the game drawing, is a clean run", "[crash]") {
    Dir d;
    {
        App a{d};
        a.Started("PS2", kKey, {}, false);
        a.TurnedOn("PS2", kKey, kMod, true);
        a.Run(3);
        a.Stopped();
    }
    App b{d};
    REQUIRE(b.Crashed("PS2", kKey).empty());
    b.Started("PS2", kKey, {kMod}, false);
    REQUIRE_FALSE(b.Watching()); // no longer new
    b.TurnedOn("PS2", kKey, kPack, true);
    for (int i = 0; i < 200; i++) {
        b.Tick(1.0); // paused: nothing drawn, no time
    }
    b.Run(59);
    REQUIRE(b.Watching());
    b.Run(1);
    REQUIRE_FALSE(b.Watching());
    App c{d};
    REQUIRE(c.Crashed("PS2", kKey).empty());
}

TEST_CASE("Crash watch: a pack for the next start is not blamed for this run", "[crash]") {
    Dir d;
    {
        App a{d};
        a.Started("PS1", kKey, {}, false);
        a.TurnedOn("PS1", kKey, kPack, false);
        REQUIRE_FALSE(a.Watching());
    }
    {
        App b{d};
        REQUIRE(b.Crashed("PS1", kKey).empty());
        REQUIRE(b.HasNew("PS1", kKey, Item::Kind::Pack));
        b.Started("PS1", kKey, {kPack}, false);
        REQUIRE(b.Watching());
    }
    App c{d};
    REQUIRE(c.Crashed("PS1", kKey) == std::vector<Item>{kPack});
}

TEST_CASE("Crash watch: a restart in place takes the waiting pack in", "[crash]") {
    Dir d;
    {
        App a{d};
        a.Started("PSP", kKey, {}, false);
        a.TurnedOn("PSP", kKey, kPack, false);
        a.Restarted({kPack});
        REQUIRE(a.Watching());
    }
    App b{d};
    REQUIRE(b.Crashed("PSP", kKey) == std::vector<Item>{kPack});
}

TEST_CASE("Crash watch: a core that failed leaves the mark", "[crash]") {
    Dir d;
    {
        App a{d};
        a.TurnedOn("PSP", kKey, kMod, false);
        a.Started("PSP", kKey, {kMod}, false);
        a.Failed();
        a.Stopped();
        a.Started("PSP", "OTHER-1", {}, false); // the next game's stop is its own
        a.Stopped();
    }
    App b{d};
    REQUIRE(b.Crashed("PSP", kKey) == std::vector<Item>{kMod});
}

TEST_CASE("Crash watch: turned off again, it is not blamed; the other still is", "[crash]") {
    Dir d;
    {
        App a{d};
        a.Started("PS2", kKey, {}, false);
        a.TurnedOn("PS2", kKey, kMod, true);
        a.TurnedOn("PS2", kKey, kPack, true);
        a.TurnedOff("PS2", kKey, Item::Kind::Mod, kMod.id);
        REQUIRE(a.Watching());
    }
    App b{d};
    REQUIRE(b.Crashed("PS2", kKey) == std::vector<Item>{kPack});
}

TEST_CASE("Crash watch: the notice comes once, after 2 s of the game", "[crash]") {
    Dir d;
    App a{d};
    a.Started("PS2", kKey, {}, true);
    REQUIRE_FALSE(a.Tick(5.0)); // nothing drawn yet
    a.Frame();
    REQUIRE_FALSE(a.Tick(1.0));
    a.Frame();
    REQUIRE(a.Tick(1.0));
    a.Frame();
    REQUIRE_FALSE(a.Tick(1.0));
    REQUIRE_FALSE(a.Watching());
}
