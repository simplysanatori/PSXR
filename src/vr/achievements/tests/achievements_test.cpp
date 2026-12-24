// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR achievements against a made-up server (fake_ra.py --run): the hashes, nothing sent signed
// out, the sign-in and its file, a set over made-up memory, an unlock on the server, the progress in
// a save state, Hardcore Mode, an unlock that waits for the server. Any other host gets no
// connection. The real RetroAchievements is never asked.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>

#include "vr/achievements/achievement_words.h"
#include "vr/achievements/achievements.h"
#include "vr/log.h"
#include "vr/mods/http.h"
#include "vr/online/key_files.h"
#include "vr/online/online_http.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"

namespace fs = std::filesystem;
namespace A = PSXR::VR::Achievements;
namespace Keys = PSXR::VR::Keys;
namespace Online = PSXR::VR::Online;
namespace Words = A::Words;
using Kind = A::Notice::Kind;

static int failures = 0;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "achievements_test: %s:%d: %s\n", __FILE__, __LINE__, #x);        \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static std::mutex g_mutex;
static std::string g_log;
static std::vector<A::Notice> g_notices;
static uint8_t g_ram[0x200000];
static std::atomic<bool> g_told{false};

static std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}
static std::string Ask(const std::string& path) {
    PSXR::VR::Mods::Http::Request r;
    r.url = "https://retroachievements.org" + path;
    r.loopback_port = std::atoi(Env("PSXR_FAKE_RA_PORT").c_str());
    return PSXR::VR::Mods::Http::Get(r).body;
}
static std::string ServerLog() { return Ask("/test/log"); }
static int Asked(const std::string& what) {
    const std::string log = ServerLog();
    int n = 0;
    for (std::size_t at = 0; (at = log.find(what, at)) != std::string::npos; at++) {
        n++;
    }
    return n;
}
static bool Until(const std::function<bool()>& done, int ms = 8000) {
    for (int i = 0; i < ms / 10; i++) {
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}
static bool Noticed(const std::string& title, const std::string& detail, Kind kind, bool badge = false) {
    return Until([&] {
        std::scoped_lock lock{g_mutex};
        for (const A::Notice& n : g_notices) {
            if (n.title == title && n.detail == detail && n.kind == kind && (n.badge != nullptr) == badge) {
                return true;
            }
        }
        return false;
    });
}
static void Forget() {
    std::scoped_lock lock{g_mutex};
    g_notices.clear();
}
static void Frames(int n) {
    for (int i = 0; i < n; i++) {
        A::Frame();
    }
}
static A::Game TestGame(const std::string& path, const std::string& hash = {}) {
    A::Game g;
    g.console = A::Console::PS1;
    g.path = path;
    g.hash = hash;
    g.read = [](uint32_t address, uint8_t* out, uint32_t bytes) -> uint32_t {
        if (address >= sizeof(g_ram)) {
            return 0;
        }
        bytes = std::min<uint32_t>(bytes, sizeof(g_ram) - address);
        std::memcpy(out, g_ram + address, bytes);
        return bytes;
    };
    return g;
}
static bool Loaded() {
    return Until([] {
        A::Frame();
        return !A::GetView()->loading && !A::GetView()->list.empty();
    });
}
static const A::Achievement* Find(const std::shared_ptr<const A::View>& v, uint32_t id) {
    for (const auto& a : v->list) {
        if (a.id == id) {
            return &a;
        }
    }
    return nullptr;
}

static void Hashes(const std::string& dir) {
    std::ifstream in(dir + "/hashes.txt");
    std::string console, file, want;
    int n = 0;
    while (in >> console >> file >> want) {
        std::string why;
        const std::string got = A::GameHash(console == "PS1"   ? A::Console::PS1
                                            : console == "PS2" ? A::Console::PS2
                                                               : A::Console::PSP,
                                            dir + "/" + file, &why);
        if (got != (want == "none" ? "" : want) || (got.empty() && why.empty())) {
            std::fprintf(stderr, "achievements_test: %s %s: %s, not %s (%s)\n", console.c_str(), file.c_str(), got.c_str(),
                         want.c_str(), why.c_str());
            failures++;
        }
        n++;
    }
    CHECK(n >= 11);
}

int main() {
    const std::string dir = Env("PSXR_FAKE_RA_DIR"), user = Env("PSXR_FAKE_RA_USER"),
                      password = Env("PSXR_FAKE_RA_PASSWORD"), token = Env("PSXR_FAKE_RA_TOKEN");
    if (dir.empty()) {
        std::fprintf(stderr, "achievements_test: run it with fake_ra.py --run\n");
        return 2;
    }
    PSXR::VR::Log::SetSink([](PSXR::VR::Log::Level, const char* line) {
        std::scoped_lock lock{g_mutex};
        g_log += line;
        g_log += '\n';
    });
    Hashes(dir);

    Online::SetTestHosts(Env("PSXR_FAKE_RA_HOSTS")); // every other host gets no connection
    const std::string data = dir + "/data";
    Online::SetDataDir(data);
    const std::string key = data + "/RetroAchievements.key";
    PSXR::VR::MemorySettingsStore store;
    const auto start = [&] {
        A::Init({.version = "0.1.0 test", .settings = &store, .unlock_sound = {},
                 .hardcore_changed = [](bool on) { g_told = on; }});
        A::SetNotice([](const A::Notice& n) {
            std::scoped_lock lock{g_mutex};
            g_notices.push_back(n);
        });
    };
    start();

    // Signed out: a whole game with Achievements and Hardcore Mode on, and not one request.
    store.Set(Keys::kAchievements, true);
    store.Set(Keys::kAchievementsHardcore, true);
    A::GameStarted(TestGame(dir + "/one.cue"));
    CHECK(!A::HardcoreActive());
    Frames(200);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    Frames(10);
    A::GameReset();
    CHECK(!A::HardcoreActive());
    CHECK(A::SaveProgress().empty());
    A::GameStopped();
    CHECK(ServerLog().empty());
    store.Set(Keys::kAchievements, false);
    store.Set(Keys::kAchievementsHardcore, false);

    // The sign-in: a wrong password, then the right one, during a game.
    A::GameStarted(TestGame(dir + "/one.cue"));
    Frames(5);
    A::SignIn(user, "wrong");
    CHECK(Until([] { return A::GetView()->message == Words::kWrongPassword; }));
    CHECK(!fs::exists(key));
    A::SignIn(user, password);
    CHECK(Until([] { return A::GetView()->message == Words::kSignedIn; }));
    CHECK(A::GetView()->user == user);
    CHECK(store.GetBool(Keys::kAchievements, false));
    struct stat st {};
    CHECK(::stat(key.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);

    // The set, and an unlock when the byte turns 5.
    CHECK(Loaded());
    auto v = A::GetView();
    CHECK(v->game == "Test Game" && v->total == 4 && v->unlocked == 0 && v->points == 41);
    CHECK(Find(v, 104) && Find(v, 104)->unsupported && !Find(v, 101)->unsupported);
    CHECK(Noticed("Test Game", "0 of 4 achievements", Kind::Game, true));
    Frames(10);
    CHECK(Asked("r=awardachievement") == 0);
    g_ram[0x100] = 5;
    Frames(2);
    CHECK(Noticed("First", "Achievement Unlocked, 5 pts", Kind::Unlocked, true));
    CHECK(Until([] { return Asked("r=awardachievement token=right a=101 h=0") == 1; }));
    CHECK(Until([] { return A::GetView()->unlocked == 1; }));
    CHECK(Find(A::GetView(), 101)->unlocked && A::GetView()->list.back().id == 101);

    // The progress goes with a state: two of three frames, saved, one more would unlock it; after a
    // reset the state brings the two back.
    std::vector<uint8_t> file(100, 0xAB);
    g_ram[0x108] = 1;
    Frames(2);
    A::AppendProgress(&file);
    CHECK(file.size() > 112);
    g_ram[0x108] = 0;
    A::GameReset();
    std::vector<uint8_t> progress = A::TakeProgress(&file);
    CHECK(file == std::vector<uint8_t>(100, 0xAB) && !progress.empty());
    CHECK(A::TakeProgress(&file).empty() && file.size() == 100);
    Frames(2);
    g_ram[0x108] = 1;
    A::LoadProgress(progress);
    Frames(1);
    CHECK(Noticed("Thrice", "Achievement Unlocked, 1 pt", Kind::Unlocked, true));

    // Pop-Ups off: still unlocked, nothing shown.
    store.Set(Keys::kAchievementPopUps, false);
    g_ram[0x104] = 3;
    Frames(2);
    CHECK(Until([] { return Asked("a=102 h=0") == 1; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    {
        std::scoped_lock lock{g_mutex};
        for (const A::Notice& n : g_notices) {
            CHECK(n.title != "Counted" || n.kind == Kind::Progress);
        }
    }
    store.Set(Keys::kAchievementPopUps, true);

    // Hardcore Mode: not in the middle of a game, but from its reset; off at once.
    store.Set(Keys::kAchievementsHardcore, true);
    CHECK(!A::HardcoreActive() && A::GetView()->message == Words::kHardcoreNext);
    CHECK(A::GameReset() && A::HardcoreActive() && A::GetView()->message == Words::kHardcoreOn);
    store.Set(Keys::kAchievementsHardcore, false);
    CHECK(!A::HardcoreActive());
    store.Set(Keys::kAchievementsHardcore, true);
    A::GameStopped();
    CHECK(!A::HardcoreActive());
    // VR <-> Flat: the same game in another core keeps its mode, whatever the switch says by now.
    A::Game over = TestGame(dir + "/one.cue");
    over.goes_on = true;
    A::GameStarted(over);
    CHECK(!A::HardcoreActive() && A::HardcoreWanted());
    A::GameStopped();
    A::GameStarted(TestGame(dir + "/one.cue"));
    CHECK(A::HardcoreActive());
    A::GameStopped();
    A::GameStarted(over);
    CHECK(A::HardcoreActive());
    A::GameStopped();

    // The next run: the kept token, hardcore from the first frame, a leaderboard, and an unlock the
    // server didn't take at first.
    A::Shutdown();
    std::memset(g_ram, 0, sizeof(g_ram));
    Forget();
    start();
    CHECK(A::GetView()->user == user);
    A::GameStarted(TestGame(dir + "/one.m3u"));
    CHECK(A::HardcoreActive() && g_told);
    CHECK(Loaded());
    CHECK(A::HardcoreActive() && A::GetView()->unlocked == 0); // three, but none in hardcore
    CHECK(Noticed("Test Game", "0 of 4 achievements, Hardcore Mode", Kind::Game, true));
    Frames(3);
    g_ram[0x111] = 77;
    g_ram[0x110] = 1;
    Frames(2);
    CHECK(Noticed("Race", "Leaderboard Started, 77", Kind::Leaderboard) || Noticed("Race", "Leaderboard Started, 000077", Kind::Leaderboard));
    g_ram[0x110] = 2;
    Frames(2);
    Ask("/test/set?refuse_award=2");
    g_ram[0x100] = 5;
    Frames(2);
    CHECK(Until([] { return Asked("a=101 h=1") == 2; })); // the second at once
    CHECK(Noticed(Words::kUnlockWaits, "", Kind::Message));
    CHECK(Until([] { return Asked("a=101 h=1") == 3; })); // paused: the session sends it again
    CHECK(Noticed(Words::kUnlockSent, "", Kind::Message));
    A::GameStopped();

    // The server's own word about the program is shown and never counted.
    Forget();
    A::GameStarted(TestGame({}, "warned"));
    CHECK(Loaded());
    CHECK(A::GetView()->total == 4 && !Find(A::GetView(), 101000001));
    Frames(5);
    CHECK(Noticed("Warning: Made Up", "The server's own words.", Kind::Message));
    CHECK(Asked("a=101000001") == 0);
    A::GameStopped();

    // A game it doesn't know: no set and no hardcore rules.
    A::GameStarted(TestGame({}, "00000000000000000000000000000000"));
    CHECK(A::HardcoreActive());
    CHECK(Until([] { A::Frame(); return !A::HardcoreActive(); }));
    CHECK(Until([] { return !A::GetView()->loading; }) && A::GetView()->list.empty() && A::GetView()->failure.empty());
    A::GameStopped();

    // The token no longer good: signed out, and the file gone.
    A::Shutdown();
    Ask("/test/set?expired=true");
    start();
    A::GameStarted(TestGame(dir + "/one.cue"));
    Frames(5);
    CHECK(Until([] { A::Frame(); return A::GetView()->message == Words::kSignInAgain; }));
    CHECK(A::GetView()->user.empty() && !fs::exists(key) && !A::HardcoreActive());
    A::GameStopped();
    Ask("/test/set?expired=false");
    A::SignIn(user, password);
    CHECK(Until([&] { return A::GetView()->user == user; }));
    A::SignOut();
    CHECK(A::GetView()->user.empty() && !fs::exists(key));
    A::Shutdown();

    // Who asked, on every request; and neither the password nor the token in the log.
    const std::string server = ServerLog();
    std::size_t lines = 0, named = 0;
    for (std::size_t at = 0; at < server.size(); at = server.find('\n', at) + 1) {
        const std::string line = server.substr(at, server.find('\n', at) - at);
        lines++;
        named += line.find("UA=PSXR/0.1.0-test (") != std::string::npos && line.find(") rcheevos/") != std::string::npos;
        if (server.find('\n', at) == std::string::npos) {
            break;
        }
    }
    CHECK(lines > 20 && lines == named);
    {
        std::scoped_lock lock{g_mutex};
        CHECK(g_log.find(password) == std::string::npos && g_log.find(token) == std::string::npos);
        CHECK(g_log.find(user) == std::string::npos);
    }
    if (failures) {
        std::fprintf(stderr, "---- server\n%s\n---- log\n%s", server.c_str(), g_log.c_str());
    }
    std::printf("achievements_test: %d failures\n", failures);
    return failures ? 1 : 0;
}
