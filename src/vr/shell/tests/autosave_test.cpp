// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Azahar VR's autosave rules for PSXR (autosave.h): the names, the list and Keep, the scheduler,
// the texts and the card's picture. Files in a folder of its own under /tmp.

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "vr/shell/autosave.h"

using namespace PSXR::VR::Autosave;
namespace fs = std::filesystem;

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

void Touch(const std::string& path) {
    std::ofstream(path) << "x";
}

void TestChoices() {
    CHECK(ClampEvery(0) == 1);
    CHECK(ClampEvery(4) == 5);
    CHECK(ClampEvery(99) == 15);
    CHECK(EveryIndex(5) == 2);
    CHECK(EveryAt(-1) == 1 && EveryAt(9) == 15);
    CHECK(ClampKeep(0) == 1 && ClampKeep(3) == 3 && ClampKeep(11) == 10);
}

void TestFiles(const fs::path& root) {
    const std::string dir = Dir(root.string());
    CHECK(dir == root.string() + "/autosave/");
    fs::create_directories(dir);
    // 2026-11-12 10:14:05 UTC
    CHECK(PathFor(dir, "SLUS-21207", 1794478445) == dir + "SLUS-21207.20261112-101405.state");
    CHECK(MenuPathFor(dir, "SLUS-21207") == dir + "SLUS-21207.menu.state");
    CHECK(ThumbPathFor(dir + "a.menu.state") == dir + "a.menu.png");

    const int64_t t0 = 1794478445;
    for (int i = 0; i < 5; i++) {
        Touch(PathFor(dir, "SLUS-21207", t0 + i * 60));
        Touch(ThumbPathFor(PathFor(dir, "SLUS-21207", t0 + i * 60)));
    }
    Touch(MenuPathFor(dir, "SLUS-21207"));
    Touch(PathFor(dir, "SLUS-21207X", t0)); // another game's
    Touch(dir + "SLUS-21207.notastamp.state");
    std::vector<Entry> all = List(dir, "SLUS-21207");
    CHECK(all.size() == 6);
    // The menu one's time is its file's (now): newest
    CHECK(!all.empty() && all[0].menu);
    CHECK(all.size() > 1 && all[1].time == t0 + 4 * 60 && !all[1].thumb.empty());
    CHECK(all.size() > 5 && all[5].time == t0);

    // Shown: the menu one and Keep of the rest
    CHECK(Shown(all, 2).size() == 3);
    CHECK(FindEntry(all, EntryId(all[2])) == 2);
    CHECK(FindEntry(all, "SLUS-21207.20000101-000000.state@0") == -1);

    // Keep 2: three of the rotation go, with their pictures; the menu one and the other game's
    // stay
    CHECK(Prune(dir, "SLUS-21207", 2) == 3);
    all = List(dir, "SLUS-21207");
    CHECK(all.size() == 3);
    CHECK(!fs::exists(ThumbPathFor(PathFor(dir, "SLUS-21207", t0))));
    CHECK(fs::exists(PathFor(dir, "SLUS-21207X", t0)));
    CHECK(fs::exists(MenuPathFor(dir, "SLUS-21207")));
    // A picture with no state goes
    Touch(ThumbPathFor(PathFor(dir, "SLUS-21207", t0 - 600)));
    Prune(dir, "SLUS-21207", 2);
    CHECK(!fs::exists(ThumbPathFor(PathFor(dir, "SLUS-21207", t0 - 600))));
    // A key with spaces (a game with no serial goes by its file name)
    Touch(PathFor(dir, "Final Fantasy III (USA)", t0));
    CHECK(List(dir, "Final Fantasy III (USA)").size() == 1);
}

void TestScheduler() {
    Scheduler s;
    Gates g;
    g.game = g.playing = g.frames_recent = true;
    CHECK(s.Blocked(Reason::Timer, 0, g) == "no game");
    s.Boot(0);
    CHECK(s.Blocked(Reason::Timer, 30'000, g) == "the game started less than a minute ago");
    CHECK(s.Blocked(Reason::Timer, 60'000, g).empty());
    for (int64_t t = 0; t <= 300'000; t += 1000) {
        s.Tick(t, true);
    }
    CHECK(s.Due(300'000));
    s.Fired(300'000);
    CHECK(!s.Due(1000));
    CHECK(s.Blocked(Reason::MenuOpen, 330'000, g) == "one was made less than a minute ago");
    CHECK(s.Blocked(Reason::MenuOpen, 360'000, g).empty());
    // Paused: no timer; the quit still (a paused game is a sound state)
    g.playing = false;
    g.paused = true;
    g.frames_recent = false;
    CHECK(s.Blocked(Reason::Timer, 400'000, g) == "the game is paused");
    CHECK(s.Blocked(Reason::Quit, 400'000, g).empty());
    CHECK(s.Blocked(Reason::MenuOpen, 400'000, g) == "the game is not running");
    g.loading_state = true;
    CHECK(s.Blocked(Reason::Quit, 400'000, g) == "a state is being saved or loaded");
    // PSXR next-memory: Azahar's memwarn: almost at the memory limit, none of them (a save state
    // needs its state more for a moment)
    Gates m;
    m.game = m.playing = m.frames_recent = true;
    m.memory_low = true;
    CHECK(s.Blocked(Reason::Timer, 400'000, m) == "memory is almost full");
    CHECK(s.Blocked(Reason::MenuOpen, 400'000, m) == "memory is almost full");
    m.playing = false;
    m.paused = true; // paused by the memory dialog, then Stop Game
    CHECK(s.Blocked(Reason::Quit, 400'000, m) == "memory is almost full");
    m.memory_low = false;
    CHECK(s.Blocked(Reason::Quit, 400'000, m).empty());
    // Paused time doesn't count; a long gap counts as two seconds
    Scheduler p;
    p.Boot(0);
    p.Tick(0, true);
    p.Tick(1000, false);
    p.Tick(60'000, true);
    CHECK(p.PlayMs() == 2000);
    s.Stop();
    CHECK(s.Blocked(Reason::Quit, 500'000, g) == "no game");
}

void TestTexts() {
    CHECK(Ago(1000, 1030, 0, 0, "d") == "Just Now");
    CHECK(Ago(1000, 1000 + 61, 0, 0, "d") == "1 Minute Ago");
    CHECK(Ago(1000, 1000 + 12 * 60, 0, 0, "d") == "12 Minutes Ago");
    CHECK(Ago(0, 3 * 3600, 5, 5, "d") == "3 Hours Ago");
    CHECK(Ago(0, 3 * 3600, 4, 5, "d") == "Yesterday");
    CHECK(Ago(0, 3 * 3600, 3, 5, "d") == "d");
    CHECK(ScopeToast(true, "Final Fantasy III") == "Autosave On for Final Fantasy III");
    CHECK(ScopeToast(false, "Dragon Quest VIII - Journey of the Cursed King") ==
          "Autosave Off for Dragon Quest VIII - Jour...");
    CHECK(ScopeToast(true, "") == "Autosave On for This Game");
    setenv("TZ", "UTC", 1);
    tzset();
    CHECK(UndoText(-1, 1794478445) == "Autosave Loaded: 10:14");
    CHECK(UndoText(0, 1794478445) == "Quick Save Loaded: 10:14");
    CHECK(UndoText(3, 1794478445) == "Slot 3 Loaded: 10:14");
    CHECK(LocalDateTime(1794478445) == "2026-11-12 10:14");
    FailureNotice f;
    CHECK(f.Show(0) == "Couldn't Autosave");
    CHECK(f.Show(60'000).empty());
    CHECK(f.Show(kFailureToastGapMs) == "Couldn't Autosave");
}

void TestFit() {
    // 4x2 white fit in 4x4: a 4x2 band in the middle, black above and below
    const std::vector<uint8_t> white(4 * 2 * 4, 255);
    const std::vector<uint8_t> out = Fit(white, 4, 2, 4, 4);
    CHECK(out.size() == 4 * 4 * 4);
    CHECK(out.size() == 64 && out[0] == 0 && out[3] == 255);         // top row black
    CHECK(out.size() == 64 && out[(1 * 4 + 1) * 4] == 255);          // band white
    CHECK(out.size() == 64 && out[(3 * 4 + 3) * 4] == 0);            // bottom row black
    // 640x448 to 200x120: 171x120, centred
    const std::vector<uint8_t> big(640 * 448 * 4, 128);
    const std::vector<uint8_t> card = Fit(big, 640, 448, kThumbW, kThumbH);
    CHECK(card.size() == static_cast<std::size_t>(kThumbW * kThumbH * 4));
    CHECK(card.size() > 400 && card[0] == 0 && card[(60 * kThumbW + 100) * 4] == 128);
    CHECK(Fit({}, 0, 0, 10, 10).empty());
    // 2048x896 shown at 4:3: 160x120, centred (the PS1 core's eye at 4x)
    const std::vector<uint8_t> eye(2048 * 896 * 4, 200);
    const std::vector<uint8_t> shown = Fit(eye, 2048, 896, kThumbW, kThumbH, 4.0f / 3.0f);
    CHECK(shown.size() > 400 && shown[(60 * kThumbW + 10) * 4] == 0 &&
          shown[(60 * kThumbW + 25) * 4] == 200);
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / ("psxr-autosave-test-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    TestChoices();
    TestFiles(dir);
    TestScheduler();
    TestTexts();
    TestFit();
    fs::remove_all(dir);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
