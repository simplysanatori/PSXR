// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online against made-up servers (fake_servers.py --run): the HTTP function's contract, the
// Tailscale rule, the logins' files, the session from sign-in to a game in its folder, and
// SteamGridDB's covers. Nothing leaves this machine: any other host gets no connection.

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include <sys/resource.h>
#include <sys/stat.h>

#include "vr/covers/cover_feed.h"
#include "vr/covers/grid_covers.h"
#include "vr/log.h"
#include "vr/mods/archive.h"
#include "vr/online/game_set.h"
#include "vr/online/key_files.h"
#include "vr/online/online_http.h"
#include "vr/mods/http.h"
#include "vr/online/romm_session.h"
#include "vr/shell/game_scan.h"

namespace fs = std::filesystem;
namespace Online = PSXR::VR::Online;
namespace RomM = PSXR::VR::Online::RomM;
namespace Covers = PSXR::VR::Covers;
using OnlineLibrary::TransportFailure;
using State = RomM::Game::State;

static int failures = 0;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "online_test: %s:%d: %s\n", __FILE__, __LINE__, #x);              \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static const std::string kServer = "https://romm.test";
static const std::string kToken = "rmm_FAKE_token_0001";
static const std::string kGridKey = "sgdb_FAKE_key_00000001";

static std::mutex g_log_mutex;
static std::string g_log;
static void KeepLog(PSXR::VR::Log::Level, const char* line) {
    std::scoped_lock lock{g_log_mutex};
    g_log += line;
    g_log += '\n';
}

static std::string Read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
static void Write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

static OnlineLibrary::HttpResponse Get(const std::string& path, const std::string& file = {},
                                       uint64_t max = 1u << 20, uint64_t resume = 0) {
    OnlineLibrary::HttpRequest r;
    r.url = kServer + path;
    r.output_path = file;
    r.max_bytes = max;
    r.resume_from = resume;
    r.headers = {{"Authorization", "Bearer " + kToken}};
    return Online::OnlineRequest(r);
}
static std::string ServerLog() { return Get("/test/log").body; }

static bool Until(const std::function<bool(const RomM::View&)>& done, int ms = 15000) {
    for (int i = 0; i < ms / 10; i++) {
        if (done(RomM::GetView())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::fprintf(stderr, "online_test: waited in vain; the last message: %s\n", RomM::GetView().message.c_str());
    return false;
}

static void SignIn(const char* answer, const char* message) {
    Get(std::string("/test/set?answer=") + answer);
    const uint32_t before = RomM::GetView().messages;
    RomM::SetServer(kServer);
    CHECK(Until([](const auto& v) { return !v.code.empty(); }));
    CHECK(RomM::GetView().code == "ABCD-1234");
    CHECK(RomM::GetView().code_address == "https://romm.test/pair/device");
    CHECK(Until([&](const auto& v) { return v.messages > before && !v.connecting; }));
    CHECK(RomM::GetView().message == message);
}

static RomM::View List(int console, int page, const std::string& search = {}) {
    RomM::Browse(console, page, search);
    CHECK(RomM::GetView().loading);
    CHECK(Until([](const auto& v) { return !v.loading; }));
    return RomM::GetView();
}

/// Downloads the one game a search finds; the message that ends it.
static std::string Fetch(int console, const std::string& search, State state = State::Ready) {
    const auto v = List(console, 0, search);
    CHECK(v.games.size() == 1);
    if (v.games.empty() || v.games[0].state != state) {
        std::fprintf(stderr, "online_test: %s: not as expected in the list\n", search.c_str());
        failures++;
        return {};
    }
    const uint32_t before = v.messages;
    RomM::Download(0);
    CHECK(Until([&](const auto& now) { return !now.is_downloading && now.messages > before; }));
    return RomM::GetView().message;
}

int main() {
    const char* romm = std::getenv("PSXR_FAKE_ROMM");
    const char* grid = std::getenv("PSXR_FAKE_GRID");
    const char* socks = std::getenv("PSXR_FAKE_SOCKS");
    if (!romm || !grid || !socks) {
        std::fprintf(stderr, "run by fake_servers.py --run\n");
        return 2;
    }
    std::signal(SIGXFSZ, SIG_IGN);
    PSXR::VR::Log::SetSink(KeepLog);
    const std::string hosts = std::string("romm.test=") + romm + ",frame-test.ts.net=" + romm +
                              ",gone.test=1,www.steamgriddb.com=" + grid + ",cdn2.steamgriddb.com=" + grid;
    Online::SetTestHosts(hosts);
    Online::SetTestProxy("socks5h://127.0.0.1:1"); // never Tailscale's own
    char temp[] = "/tmp/psxr-online-test-XXXXXX";
    const fs::path root = ::mkdtemp(temp);
    const fs::path data = root / "data", roms = root / "library";

    // ---- The HTTP function ----
    {
        OnlineLibrary::HttpRequest r;
        r.url = "http://romm.test/test/log"; // plain http: the player's own server
        CHECK(Online::OnlineRequest(r).status == 200);
        PSXR::VR::Mods::Http::Request plain; // nothing else may ask for it (mods, packs, covers)
        plain.url = std::string("http://127.0.0.1:") + romm + "/test/log";
        CHECK(PSXR::VR::Mods::Http::Get(plain).status == 0);
        plain.plain_http = true;
        CHECK(PSXR::VR::Mods::Http::Get(plain).status == 200);
        for (const char* at : {"localhost:8080", "192.168.1.20", "10.0.0.2:3000", "172.16.4.4", "100.100.1.1", "nas:8080", "nas.local"}) {
            CHECK(Online::IsHomeAddress(at));
        }
        for (const char* at : {"romm.example.com", "8.8.8.8", "172.32.0.1", "192.169.1.1", "192.168.1.20.example.com", "pc.tail.ts.net", ""}) {
            CHECK(!Online::IsHomeAddress(at));
        }
        r.url = "https://other.test/";
        CHECK(Online::OnlineRequest(r).failure == TransportFailure::NoConnection);
        r.url = "https://gone.test/";
        CHECK(Online::OnlineRequest(r).failure == TransportFailure::NoConnection);
        const std::string file = (root / "part").string();
        const std::string alpha = "/api/roms/1/content/x";
        CHECK(Get(alpha, file, 1000).failure == TransportFailure::TooLarge);
        CHECK(!fs::exists(file) || fs::file_size(file) <= 1000);
        auto whole = Get(alpha, file, 300000);
        CHECK(whole.status == 200 && whole.file_bytes == 300000 && whole.failure == TransportFailure::None);
        const std::string bytes = Read(file);
        fs::resize_file(file, 1234);
        auto rest = Get(alpha, file, 300000, 1234);
        CHECK(rest.status == 206 && rest.file_bytes == 300000 && Read(file) == bytes);
        CHECK(Get("/nothing", file + "2").status == 404 && !fs::exists(file + "2"));
        const auto page = Get("/api/roms/13/content/x", file + "2"); // a web page
        CHECK(page.status == 200 && page.file_bytes == 0 && page.failure == TransportFailure::None);
        CHECK(!fs::exists(file + "2"));
        // A full disk (this process may write no file past 100000 bytes).
        rlimit old{};
        ::getrlimit(RLIMIT_FSIZE, &old);
        const rlimit small{100000, old.rlim_max};
        ::setrlimit(RLIMIT_FSIZE, &small);
        CHECK(Get(alpha, file + "3").failure == TransportFailure::DiskError);
        ::setrlimit(RLIMIT_FSIZE, &old);
        r.url = kServer + "/api/roms/12/content/x";
        r.headers = {{"Authorization", "Bearer " + kToken}};
        r.output_path = file + "4";
        r.progress = [](uint64_t done, uint64_t) { return done < 100000; };
        CHECK(Online::OnlineRequest(r).failure == TransportFailure::Cancelled);
    }

    // ---- Tailscale's proxy ----
    CHECK(Online::IsTailnetAddress("https://box.tail1234.ts.net/romm"));
    CHECK(Online::IsTailnetAddress("https://100.64.0.1:8443") && Online::IsTailnetAddress("100.127.255.255"));
    CHECK(!Online::IsTailnetAddress("https://100.128.0.1") && !Online::IsTailnetAddress("https://100.63.0.1"));
    CHECK(!Online::IsTailnetAddress("https://ts.net.example.org") && !Online::IsTailnetAddress("https://romm.test/x.ts.net"));
    CHECK(!Online::IsTailnetAddress("https://a.ts.net@romm.test/"));
    {
        OnlineLibrary::HttpRequest r;
        r.url = "https://frame-test.ts.net/test/log";
        CHECK(Online::OnlineRequest(r).status == 200); // no proxy there: as any other
        CHECK(ServerLog().find("SOCKS") == std::string::npos);
        Online::SetTestProxy(std::string("socks5h://127.0.0.1:") + socks);
        r.url = "https://frame-test.ts.net/api/platforms";
        CHECK(Online::OnlineRequest(r).status == 401);
        CHECK(Online::OnlineRequest(r).status == 401);
        std::string log = ServerLog();
        int through = 0;
        for (std::size_t at = 0; (at = log.find("SOCKS", at)) != std::string::npos; at++) {
            through++;
        }
        CHECK(through == 3); // the one question, then both requests
        CHECK(Get("/api/platforms").status == 200);
        CHECK(ServerLog().find("SOCKS") == std::string::npos); // any other host goes straight
        Online::SetTestProxy("socks5h://127.0.0.1:1");
    }

    // ---- The logins' files ----
    const auto mode = [&](const char* name) {
        struct stat st {};
        return ::stat((data / name).c_str(), &st) == 0 ? static_cast<int>(st.st_mode & 0777) : -1;
    };
    Online::SetDataDir(data.string());
    CHECK(Online::SteamGridDbKey().empty());
    CHECK(Online::SetSteamGridDbKey("  " + kGridKey + " \n"));
    CHECK(Read(data / "SteamGridDB.key") == kGridKey && mode("SteamGridDB.key") == 0600);
    Write(data / "SteamGridDB.key", "\n " + kGridKey + "\r\n"); // copied there by hand
    ::chmod((data / "SteamGridDB.key").c_str(), 0644);
    Online::SetDataDir(data.string());
    CHECK(Online::SteamGridDbKey() == kGridKey && mode("SteamGridDB.key") == 0600);
    CHECK(Online::SetSteamGridDbKey("") && !fs::exists(data / "SteamGridDB.key"));

    // ---- Sign-in ----
    fs::create_directories(roms / "PSP games");
    std::vector<RomM::Folder> folders{{roms.string(), true}};
    std::string added;
    int rescans = 0;
    const RomM::Host host{.version = "test",
                          .folders = [&] { return folders; },
                          .add_folder = [&](const std::string& path) { added = path; },
                          .rescan = [&] { rescans++; }};
    RomM::Init(host);
    CHECK(RomM::GetView().server.empty());
    RomM::SetServer("romm test");
    CHECK(RomM::GetView().message == "Not a Server Address");
    CHECK(!fs::exists(data / "RomM.key"));
    SignIn("deny", "RomM Sign-In Refused");
    CHECK(!RomM::GetView().signed_in && RomM::GetView().code.empty());
    SignIn("expire", "The Code Ran Out");
    // Stopped while it waits, and the server gone.
    Get("/test/set?answer=wait");
    RomM::ToggleSignIn();
    CHECK(Until([](const auto& v) { return !v.code.empty(); }));
    RomM::ToggleSignIn();
    CHECK(!RomM::GetView().connecting && RomM::GetView().code.empty());
    {
        const uint32_t before = RomM::GetView().messages;
        RomM::SetServer("https://gone.test");
        CHECK(Until([&](const auto& v) { return v.messages > before && !v.connecting; }));
        CHECK(RomM::GetView().message == "The Server Does Not Answer");
    }
    ServerLog();
    SignIn("approve", "Signed In to RomM");
    CHECK(ServerLog().find("scopes me.read,platforms.read,roms.read") != std::string::npos);
    CHECK(RomM::GetView().signed_in && RomM::GetView().server == "romm.test");
    CHECK(mode("RomM.key") == 0600);
    const std::string account = Read(data / "RomM.key");
    CHECK(account.rfind(kServer + "\n" + kToken + "\npsxr-", 0) == 0 && account.back() == '\n');
    // The same over plain http to the server itself, typed without http://, then over https again.
    Online::SetTestHosts("");
    Get("/test/set?answer=approve");
    {
        const uint32_t before = RomM::GetView().messages;
        RomM::SetServer(std::string("127.0.0.1:") + romm);
        CHECK(Until([&](const auto& v) { return v.messages > before && !v.connecting; }));
        CHECK(RomM::GetView().message == "Signed In to RomM" && RomM::GetView().signed_in);
        CHECK(Read(data / "RomM.key").rfind(std::string("http://127.0.0.1:") + romm + "\n" + kToken, 0) == 0);
    }
    Online::SetTestHosts(hosts);
    // Boto's file, as the player copies it.
    RomM::Shutdown();
    Write(data / "RomM.key", kServer + "\n" + kToken + "\nbotovr-0123456789abcdef0123456789abcdef\n");
    RomM::Init(host);
    CHECK(RomM::GetView().signed_in && RomM::GetView().server == "romm.test");

    // ---- Browse ----
    auto page = List(RomM::PS1, 0);
    CHECK(page.total > 14 && page.Pages() == (page.total + 5) / 6 && page.games.size() == 6);
    CHECK(page.games[0].name == "Alpha Test" && page.games[0].size == 300000 && page.games[0].state == State::Ready);
    CHECK(page.games[3].state == State::Unplayable); // ../../evil.pbp
    CHECK(page.games[4].state == State::Unplayable); // .rar
    page = List(RomM::PS1, 2);
    CHECK(page.games.size() == 6 && page.games[1].name == "Zeta Test");
    page = List(RomM::PS1, 1);
    CHECK(page.games.size() == 6 && page.games[4].name == "ControlName");
    CHECK(List(RomM::PS2, 0).games.size() == 2 && List(RomM::PSP, 0).games.size() == 2);
    CHECK(List(RomM::PS1, 0, "nothing").games.empty());

    // ---- Download ----
    CHECK(Fetch(RomM::PS1, "Alpha") == "Downloaded: Alpha Test");
    CHECK(fs::file_size(roms / "PS1" / "Alpha Test (USA).pbp") == 300000);
    CHECK(rescans == 1);
    CHECK(List(RomM::PS1, 0, "Alpha").games[0].state == State::Present);
    CHECK(Fetch(RomM::PSP, "Third") == "Downloaded: Third Test");
    CHECK(fs::exists(roms / "PSP games" / "Third Test (USA).cso")); // the folder that is there
    // Cut in half, then gone on with.
    ServerLog();
    CHECK(Fetch(RomM::PS1, "Broken") == "The Server Does Not Answer");
    CHECK(fs::file_size(roms / "PS1" / "Broken Once (USA).pbp.part") == 200000);
    CHECK(Fetch(RomM::PS1, "Broken") == "Downloaded: Broken Once");
    CHECK(ServerLog().find("range=bytes=200000-") != std::string::npos);
    CHECK(fs::file_size(roms / "PS1" / "Broken Once (USA).pbp") == 400000);
    CHECK(Fetch(RomM::PS1, "Wrong Hash") == "The Server's Answer Could Not Be Used");
    CHECK(!fs::exists(roms / "PS1" / "Wrong Hash (USA).pbp") && !fs::exists(roms / "PS1" / "Wrong Hash (USA).pbp.part"));
    CHECK(Fetch(RomM::PS1, "Web Page") == "The Server's Answer Could Not Be Used");
    {
        rlimit old{};
        ::getrlimit(RLIMIT_FSIZE, &old);
        const rlimit small{1000000, old.rlim_max};
        ::setrlimit(RLIMIT_FSIZE, &small);
        CHECK(Fetch(RomM::PS1, "Big Game") == "Could Not Write the File");
        ::setrlimit(RLIMIT_FSIZE, &old);
        CHECK(Fetch(RomM::PS1, "Big Game") == "Downloaded: Big Game");
    }
    // Stopped.
    {
        const auto v = List(RomM::PS1, 0, "Slow Game");
        RomM::Download(0);
        CHECK(Until([](const auto& now) { return now.percent > 5 && now.downloading == 0; }));
        RomM::Download(0); // one at a time
        RomM::CancelDownload();
        CHECK(Until([&](const auto& now) { return !now.is_downloading; }));
        CHECK(RomM::GetView().message == "Download Stopped" && v.games.size() == 1);
    }
    // A file that came there since the list was read is left as it is.
    {
        List(RomM::PS1, 0, "Zeta");
        Write(roms / "PS1" / "Zeta Test (USA).pbp", "mine");
        const uint32_t before = RomM::GetView().messages;
        RomM::Download(0);
        CHECK(Until([&](const auto& now) { return !now.is_downloading && now.messages > before; }));
        CHECK(Read(roms / "PS1" / "Zeta Test (USA).pbp") == "mine");
    }

    // ---- Games of several files ----
    CHECK(Fetch(RomM::PS1, "Two Discs") == "Downloaded: Two Discs");
    const fs::path two = roms / "PS1" / "Two Discs";
    CHECK(fs::file_size(two / "Two Discs (Disc 1).bin") == 200000 && fs::exists(two / "Two Discs (Disc 2).cue"));
    CHECK(Read(two / "Two Discs.m3u") == "Two Discs (Disc 1).cue\nTwo Discs (Disc 2).cue\n");
    CHECK(List(RomM::PS1, 0, "Two").games[0].state == State::Present);
    for (const char* bad : {"Zip Escape", "Cue Escape", "Zip Bomb"}) {
        CHECK(Fetch(RomM::PS1, bad) == "This Game's Files Could Not Be Used");
        CHECK(!fs::exists(roms / "PS1" / bad));
    }
    CHECK(!fs::exists(root / "escape.bin") && !fs::exists(roms / "escape.bin"));

    // ---- A game in an archive of the player's ----
    // Nothing of an archive stays that is no game: no work folder, no part, no folder of its own.
    const auto clean = [&](const std::string& name) {
        for (const auto& entry : fs::recursive_directory_iterator(root)) {
            const std::string file = entry.path().filename().string();
            if (file.starts_with(".psxr-") || file.find("climbed") != std::string::npos ||
                file.rfind(name + " (USA)", 0) == 0) {
                std::fprintf(stderr, "online_test: %s: left behind: %s\n", name.c_str(), entry.path().c_str());
                return false;
            }
        }
        return true;
    };
    CHECK(Fetch(RomM::PS1, "Zip Game") == "Downloaded: Zip Game"); // its own folder in the zip is taken off
    CHECK(fs::file_size(roms / "PS1" / "Zip Game (USA)" / "Zip Game (USA).bin") == 200000);
    CHECK(fs::exists(roms / "PS1" / "Zip Game (USA)" / "Zip Game (USA).cue"));
    CHECK(List(RomM::PS1, 0, "Zip Game").games[0].state == State::Present);
    CHECK(Fetch(RomM::PS2, "Boxed Two") == "Downloaded: Boxed Two");
    CHECK(fs::file_size(roms / "PS2" / "Boxed Two (USA)" / "Boxed Two (USA).elf") == 700000);
    CHECK(List(RomM::PS2, 0, "Boxed").games[0].state == State::Present);
    CHECK(Fetch(RomM::PSP, "Boxed Three") == "Downloaded: Boxed Three");
    CHECK(fs::file_size(roms / "PSP games" / "Boxed Three (USA)" / "Boxed Three (USA).cso") == 300000);
    CHECK(List(RomM::PSP, 0, "Boxed").games[0].state == State::Present);
    CHECK(Fetch(RomM::PS1, "Playlist Zip") == "Downloaded: Playlist Zip"); // his own playlist, as he wrote it
    CHECK(Read(roms / "PS1" / "Playlist Zip (USA)" / "Mine.m3u").rfind("# mine\n", 0) == 0);
    for (const char* bad : {"Junk Zip", "Climbing Zip", "Rooted Zip", "Backslash Zip", "Linked Zip", "Huge Zip",
                            "Lying Zip", "Short Zip", "Flipped Zip", "Papers Zip"}) {
        CHECK(Fetch(RomM::PS1, bad) == "This Game's Files Could Not Be Used");
        CHECK(clean(bad));
    }
    CHECK(!fs::exists("/tmp/psxr-rooted.bin"));
    // The line cut: the next time starts from its first byte.
    ServerLog();
    CHECK(Fetch(RomM::PS1, "Lost Line Zip") == "The Server Does Not Answer");
    CHECK(clean("Lost Line Zip"));
    CHECK(Fetch(RomM::PS1, "Lost Line Zip") == "Downloaded: Lost Line Zip");
    CHECK(ServerLog().find("range=bytes=") == std::string::npos);
    // Stopped, in the download and in the unpacking.
    for (const char* name : {"Slow Zip", "Long Zip"}) {
        const bool unpacking = name[0] == 'L';
        const uint32_t before = List(RomM::PS1, 0, name).messages;
        RomM::Download(0);
        CHECK(Until([&](const auto& now) { return unpacking ? now.unpacking : now.percent > 5; }));
        RomM::CancelDownload();
        CHECK(Until([&](const auto& now) { return !now.is_downloading && now.messages > before; }));
        CHECK(RomM::GetView().message == "Download Stopped");
        CHECK(clean(name));
    }
    // More than the drive holds, said by the server; and a disk that is full while it unpacks.
    CHECK(Fetch(RomM::PS1, "Whole Drive Zip") == "Could Not Write the File");
    CHECK(clean("Whole Drive Zip"));
    {
        rlimit old{};
        ::getrlimit(RLIMIT_FSIZE, &old);
        const rlimit small{1000000, old.rlim_max};
        ::setrlimit(RLIMIT_FSIZE, &small);
        CHECK(Fetch(RomM::PS1, "Long Zip") == "Could Not Write the File");
        ::setrlimit(RLIMIT_FSIZE, &old);
        CHECK(clean("Long Zip"));
    }
    // A folder that came there since the list was read is left as it is.
    {
        const uint32_t before = List(RomM::PS1, 0, "Late Zip").messages;
        Write(roms / "PS1" / "Late Zip (USA)" / "mine.txt", "mine");
        RomM::Download(0);
        CHECK(Until([&](const auto& now) { return !now.is_downloading && now.messages > before; }));
        CHECK(RomM::GetView().message == "A File with This Name Is There");
        const fs::path late = roms / "PS1" / "Late Zip (USA)";
        CHECK(Read(late / "mine.txt") == "mine" && !fs::exists(late / "Zip Game (USA).bin"));
        fs::remove_all(late);
        CHECK(clean("Late Zip"));
    }
    // .7z, where the build opens it; else it is greyed out (Android's).
    const bool has_7z = !List(RomM::PS1, 0, "Seven Game").games.empty();
    std::printf("7z archives: %s\n", has_7z ? "tested" : "NOT TESTED (no bsdtar here)");
    if (has_7z && PSXR::VR::Mods::Archive::Opens(PSXR::VR::Mods::Archive::Kind::SevenZip)) {
        ::setenv("PSXR_MODS_NO_LIBARCHIVE", "1", 1);
        CHECK(List(RomM::PS1, 0, "Seven Game").games[0].state == State::Unplayable);
        ::unsetenv("PSXR_MODS_NO_LIBARCHIVE");
        CHECK(Fetch(RomM::PS1, "Seven Game") == "Downloaded: Seven Game");
        CHECK(fs::file_size(roms / "PS1" / "Seven Game (USA)" / "Seven Game (USA).bin") == 200000);
        CHECK(List(RomM::PS1, 0, "Seven Game").games[0].state == State::Present);
        for (const char* bad : {"Climbing Seven", "Short Seven", "Flipped Seven"}) {
            CHECK(Fetch(RomM::PS1, bad) == "This Game's Files Could Not Be Used");
            CHECK(clean(bad));
        }
    }
    {
        // Each in the games list, once: a sheet's track is none of its own
        std::map<std::string, int> listed;
        for (const auto& g : PSXR::VR::Games::ScanFolders({}, {roms.string()})) {
            listed[g.file_name]++;
        }
        CHECK(listed["Zip Game (USA)"] == 2); // and Lost Line Zip's, the same game inside
        CHECK(listed["Boxed Two (USA)"] == 1 && listed["Boxed Three (USA)"] == 1);
        CHECK(!has_7z || listed["Seven Game (USA)"] == 1);
    }

    // Beside the others, in a folder whose subfolders are not looked in; never over a file.
    folders = {{(root / "flat").string(), false}};
    fs::create_directories(root / "flat");
    Write(root / "flat" / "Two Discs (Disc 2).bin", "mine");
    CHECK(Fetch(RomM::PS1, "Two Discs") == "A File with This Name Is There");
    CHECK(Read(root / "flat" / "Two Discs (Disc 2).bin") == "mine");
    CHECK(!fs::exists(root / "flat" / "Two Discs (Disc 1).bin"));
    fs::remove(root / "flat" / "Two Discs (Disc 2).bin");
    CHECK(Fetch(RomM::PS1, "Two Discs") == "Downloaded: Two Discs");
    CHECK(fs::exists(root / "flat" / "Two Discs (Disc 1).cue"));
    CHECK(Fetch(RomM::PS1, "Zip Game") == "Downloaded: Zip Game");
    CHECK(fs::exists(root / "flat" / "Zip Game (USA).cue") && !fs::exists(root / "flat" / "Zip Game (USA)"));
    CHECK(List(RomM::PS1, 0, "Zip Game").games[0].state == State::Present);
    // Nothing of the work folders stays behind.
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        CHECK(!entry.path().filename().string().starts_with(".psxr-"));
    }
    // No games folder at all.
    folders.clear();
    CHECK(Fetch(RomM::PS2, "Second") == "Downloaded: Second Test");
    CHECK(fs::exists(data / "Games" / "PS2" / "Second Test (USA).elf") && added == (data / "Games").string());
    // What a scan makes of it.
    {
        const auto found = PSXR::VR::Games::ScanFolders({}, {roms.string()});
        int discs = 0;
        for (const auto& g : found) {
            discs += g.file_name.rfind("Two Discs", 0) == 0 ? 1 : 0;
        }
        std::printf("a scan of the library: %zu games, %d of them Two Discs' (playlist and sheets)\n",
                    found.size(), discs);
        CHECK(found.size() >= 4);
    }

    // ---- The sign-in ends on the server, and here ----
    Get("/test/set?token=rmm_FAKE_other_token");
    RomM::Browse(RomM::PS1, 0, {});
    CHECK(Until([](const auto& v) { return !v.loading; }));
    CHECK(!RomM::GetView().signed_in && RomM::GetView().failure == "Sign In Again");
    CHECK(Read(data / "RomM.key").find(kToken) == std::string::npos);
    Get("/test/set?token=" + kToken);
    SignIn("approve", "Signed In to RomM");
    RomM::SignOut();
    CHECK(!RomM::GetView().signed_in && Read(data / "RomM.key").find(kToken) == std::string::npos);
    RomM::SetServer("");
    CHECK(!fs::exists(data / "RomM.key") && RomM::GetView().server.empty());
    RomM::Shutdown();

    // ---- SteamGridDB's covers ----
    {
        const std::string dir = (data / "covers/").string();
        Covers::Library library(dir);
        library.UseGrid(true);
        Covers::GridCovers source(Online::OnlineRequest);
        const auto game = [](const char* stem) {
            return Covers::Game{Common::GameSystem::PS1, Covers::KeyOf(Common::GameSystem::PS1, stem), stem};
        };
        using Covers::Outcome;
        ServerLog();
        CHECK(source.Download(library, game("Alpha Test (USA)"), "", 1000) == Outcome::NotThere); // no key
        CHECK(ServerLog().find("GRID") == std::string::npos);
        CHECK(source.Download(library, game("Alpha Test (USA)"), "sgdb_FAKE_key_wrong_one", 1000) == Outcome::Failed);
        CHECK(source.TakeRefused() && !source.TakeRefused());
        ServerLog();
        CHECK(source.Download(library, game("Alpha Test (USA)"), "sgdb_FAKE_key_wrong_one", 1000) == Outcome::Failed);
        CHECK(ServerLog().find("GRID") == std::string::npos); // not for every game of the list
        CHECK(library.Wanted(game("Alpha Test (USA)"), 1000));
        CHECK(source.Download(library, game("Alpha Test (USA)"), kGridKey, 1000) == Outcome::Got);
        const std::string log = ServerLog();
        CHECK(log.find("GRID /grid/alt.png key=no") != std::string::npos); // the best style, and no key sent there
        CHECK(library.Shown(game("Alpha Test (USA)")).find("/steamgriddb/") != std::string::npos);
        CHECK(!library.Wanted(game("Alpha Test (USA)"), 1000));
        CHECK(source.Download(library, game("Only JPEG"), kGridKey, 1000) == Outcome::NotThere);
        CHECK(source.Download(library, game("No Such Game"), kGridKey, 1000) == Outcome::NotThere);
        CHECK(library.GridKnownMissing(game("No Such Game"), 1000) && Covers::Library(dir).GridKnownMissing(game("No Such Game"), 1000));
        library.ForgetGridMissing();
        CHECK(!library.GridKnownMissing(game("No Such Game"), 1000));
        Online::SetTestHosts("www.steamgriddb.com=1");
        CHECK(source.Download(library, game("Second Test"), kGridKey, 1000) == Outcome::Failed && !source.TakeRefused());
        Online::SetTestHosts(hosts);
    }

    // Nothing of a login, an address or a code in the log.
    {
        std::scoped_lock lock{g_log_mutex};
        for (const char* secret : {"rmm_", "sgdb_", "romm.test", "ABCD", "dc_fake", "Bearer", "/api/"}) {
            CHECK(g_log.find(secret) == std::string::npos);
        }
        std::printf("%s", g_log.c_str());
    }
    std::error_code ec;
    fs::remove_all(root, ec);
    std::printf("online_test: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
