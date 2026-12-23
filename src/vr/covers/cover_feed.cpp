// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/covers/cover_feed.h"

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "common/cover_strings.h"
#include "frame_xr/menu/cover_art.h"
#include "vr/covers/cover_png.h"
#include "vr/log.h"
#include "vr/online/key_files.h"
#include "vr/online/online_http.h"
#include "vr/settings_store.h"

namespace PSXR::VR::Covers {

namespace {

namespace fs = std::filesystem;
using FrameXr::Menu::GameEntry;
using FrameXr::Menu::GameIcon;
using FrameXr::Menu::GamesList;
using FrameXr::Menu::GamesSnapshot;

bool Covered(Common::GameSystem system) {
    return system == Common::GameSystem::PS1 || system == Common::GameSystem::PS2 ||
           system == Common::GameSystem::PSP;
}

Game GameOf(const GameEntry& e) {
    return Game{e.system, e.key, e.file_name};
}

/// HTTPS, or a folder for the names lists (PSXR_COVERS_NAMES=<dir>: <repository>.json, the
/// tests' stand-in for api.github.com's tree, so a test fetches covers only).
RawReply GetCover(const std::string& host, const std::string& path, std::size_t max_bytes,
                  const std::atomic_bool* cancel) {
    const char* names = std::getenv("PSXR_COVERS_NAMES");
    if (names && *names && host == "https://api.github.com") {
        const std::string prefix = "/repos/libretro-thumbnails/";
        const std::size_t end = path.find('/', prefix.size());
        RawReply out;
        if (path.rfind(prefix, 0) == 0 && end != std::string::npos) {
            const std::string file =
                std::string(names) + "/" + path.substr(prefix.size(), end - prefix.size()) + ".json";
            std::ifstream in(file, std::ios::binary);
            out.body.assign(std::istreambuf_iterator<char>(in), {});
            out.status = in || !out.body.empty() ? 200 : 404;
            VR_LOG_INFO("covers: names from %s (%s)", file.c_str(),
                        out.status == 200 ? "read" : "missing");
        }
        return out;
    }
    RawReply reply = HttpsGet(host, path, max_bytes, cancel);
    if (reply.error == "Reply too large") {
        reply.error = "Download too large"; // Azahar's word for it (Fetch's stop rule)
    }
    return reply;
}

std::mutex g_live_mutex;
CoverFeed* g_live = nullptr; ///< the feed there is
ShellHooks g_hooks;
std::atomic_bool g_running{false}; ///< a game runs (GameRunning)

/// A job for the feed there is (none: dropped).
void PostLive(std::function<void(CoverFeed&)> job) {
    std::scoped_lock lock{g_live_mutex};
    if (g_live) {
        g_live->Post(std::move(job));
    }
}

bool IsPng(const std::string& bytes) {
    return DecodePng(bytes).has_value();
}

} // namespace

void SetShellHooks(ShellHooks hooks) {
    std::scoped_lock lock{g_live_mutex};
    g_hooks = std::move(hooks);
}

void ToggleFavourite(const std::string& path) {
    PostLive([path](CoverFeed& f) { f.DoFavourite(path); });
}

void ChooseCover(const std::string& path, CoverAction action) {
    PostLive([path, action](CoverFeed& f) { f.DoCover(path, action); });
}

void DownloadThumbnails(const std::vector<std::string>& paths) {
    PostLive([paths](CoverFeed& f) { f.DoDownload(paths); });
}

void UseOwnImage(const std::string& path, const std::string& png) {
    PostLive([path, png](CoverFeed& f) { f.DoOwn(path, png); });
}

void GameRunning(bool running) {
    if (g_running.exchange(running) && !running) {
        PostLive([](CoverFeed& f) { f.AskSoon(); });
    }
}

void GridKeyChanged() {
    PostLive([](CoverFeed& f) { f.DoGridKey(); });
}

uint64_t KeyOf(Common::GameSystem system, const std::string& file_name) {
    uint64_t hash = 14695981039346656037ull; // FNV-1a
    hash = (hash ^ static_cast<uint64_t>(system)) * 1099511628211ull;
    for (const char c : file_name) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    }
    return hash == 0 ? 1 : hash;
}

CoverFeed::CoverFeed(SettingsStore& store_, std::string dir_, Publish publish_)
    : store{store_}, library{dir_}, publish{std::move(publish_)}, dir{std::move(dir_)},
      grid{[this](OnlineLibrary::HttpRequest request) {
          request.progress = [this](uint64_t, uint64_t) { return !cancel.load(); };
          return Online::OnlineRequest(request);
      }} {
    LoadFavourites();
    library.UseGrid(!Online::SteamGridDbKey().empty());
    static std::once_flag once;
    std::call_once(once, [] { Online::OnSteamGridDbKey(GridKeyChanged); });
    subscription = store.Subscribe(kDownloadKey, [this](auto&, auto&) {
        std::scoped_lock lock{mutex};
        wanted = true;
        stopped = false; // turned on again: ask again
        cv.notify_all();
    });
    thread = std::thread([this] { Worker(); });
    std::scoped_lock lock{g_live_mutex};
    g_live = this;
}

CoverFeed::~CoverFeed() {
    {
        std::scoped_lock lock{g_live_mutex};
        if (g_live == this) {
            g_live = nullptr;
        }
    }
    if (subscription) {
        store.Unsubscribe(subscription);
    }
    {
        std::scoped_lock lock{mutex};
        quit = true;
        cv.notify_all();
    }
    cancel = true;
    if (thread.joinable()) {
        thread.join();
    }
}

void CoverFeed::Listed(GamesList list) {
    std::scoped_lock out{publishing};
    {
        std::scoped_lock lock{mutex};
        last = list;
        wanted = true;
        // PSXR next-files: Azahar's Listed: the new games, asked about (DoScanned)
        jobs.push_back([list](CoverFeed& f) { f.DoScanned(list); });
        cv.notify_all();
    }
    publish(Dress(list));
}

std::shared_ptr<const GameIcon> CoverFeed::CoverOf(const std::string& file) {
    std::error_code ec;
    const auto time = fs::last_write_time(file, ec);
    const int64_t when = ec ? 0 : static_cast<int64_t>(time.time_since_epoch().count());
    {
        std::scoped_lock lock{mutex};
        if (const auto it = cache.find(file); it != cache.end() && it->second.first == when) {
            return it->second.second;
        }
    }
    std::ifstream in(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    std::shared_ptr<const GameIcon> icon;
    if (const auto image = DecodePng(bytes)) {
        icon = std::make_shared<const GameIcon>(FrameXr::Menu::ComposeCover(*image));
    } else {
        VR_LOG_WARNING("covers: %s is not a PNG this reads (8-bit, not interlaced)", file.c_str());
    }
    std::scoped_lock lock{mutex};
    cache[file] = {when, icon};
    return icon;
}

GamesList CoverFeed::Dress(const GamesList& list) {
    if (!list) {
        return list;
    }
    auto out = std::make_shared<GamesSnapshot>(*list);
    std::set<uint64_t> favoured;
    {
        std::scoped_lock lock{mutex};
        favoured = favourites;
    }
    for (GameEntry& e : out->games) {
        if (!Covered(e.system)) {
            continue;
        }
        if (e.key == 0) {
            e.key = KeyOf(e.system, e.file_name);
        }
        e.favorite = favoured.count(e.key) != 0; // Azahar's favorited_ids
        if (const std::string file = library.Shown(GameOf(e)); !file.empty()) {
            e.cover = CoverOf(file);
        }
    }
    return out;
}

void CoverFeed::Post(std::function<void(CoverFeed&)> job) {
    std::scoped_lock lock{mutex};
    jobs.push_back(std::move(job));
    cv.notify_all();
}

void CoverFeed::Worker() {
    for (;;) {
        GamesList list;
        std::deque<std::function<void(CoverFeed&)>> todo;
        {
            std::unique_lock lock{mutex};
            const auto ready = [&] {
                return quit || wanted || !jobs.empty() ||
                       (ask_at && std::chrono::steady_clock::now() >= *ask_at);
            };
            if (ask_at) {
                cv.wait_until(lock, *ask_at, ready);
            } else {
                cv.wait(lock, ready);
            }
            if (quit) {
                return;
            }
            if (ask_at && std::chrono::steady_clock::now() >= *ask_at) { // AskSoon's
                ask_at.reset();
                jobs.push_back([](CoverFeed& f) { f.AskForNewGames(); });
            }
            todo.swap(jobs);
            if (todo.empty()) {
                wanted = false;
            }
            list = last;
        }
        if (!todo.empty()) { // asked for: before the automatic ones, which go on after
            for (auto& job : todo) {
                job(*this);
            }
            while (!fetches.empty()) {
                {
                    std::scoped_lock lock{mutex};
                    if (quit) {
                        return;
                    }
                }
                const Fetch fetch = fetches.front();
                fetches.pop_front();
                RunFetch(fetch);
            }
            continue;
        }
        if (!list || !store.GetBool(kDownloadKey, false) || !NetworkUp()) {
            continue;
        }
        bool got = false;
        for (const GameEntry& listed : list->games) {
            {
                std::scoped_lock lock{mutex};
                if (!jobs.empty()) {
                    wanted = true; // the asked for first, then this again
                }
                if (quit || stopped || wanted) {
                    break; // a newer list, a tile's Options, or no more asking
                }
            }
            if (!Covered(listed.system)) {
                continue;
            }
            GameEntry e = listed;
            if (e.key == 0) {
                e.key = KeyOf(e.system, e.file_name);
            }
            const Game game = GameOf(e);
            const std::time_t now = std::time(nullptr);
            if (!library.Wanted(game, now)) {
                continue;
            }
            const Outcome outcome = FetchArt(game, Art::Box);
            VR_LOG_INFO("covers: %s: %s", e.file_name.c_str(),
                        outcome == Outcome::Got        ? "got"
                        : outcome == Outcome::NotThere ? "not there"
                        : outcome == Outcome::Stop     ? "failed, no more this run"
                                                       : "failed");
            if (outcome == Outcome::Got) {
                got = true;
                // each as it comes, on the newest list (Listed may have sent one since)
                std::scoped_lock out{publishing};
                GamesList newest;
                {
                    std::scoped_lock lock{mutex};
                    newest = last;
                }
                publish(Dress(newest));
            } else if (outcome == Outcome::Stop) {
                std::scoped_lock lock{mutex};
                stopped = true;
            }
        }
        (void)got;
    }
}

Outcome CoverFeed::FetchArt(const Game& game, Art art) {
    const Get get = [this](const std::string& host, const std::string& path,
                           std::size_t max_bytes) { return GetCover(host, path, max_bytes, &cancel); };
    const std::time_t now = std::time(nullptr);
    const Outcome outcome = Download(get, library, game, art, now, IsPng);
    if (outcome != Outcome::NotThere || art != Art::Box) {
        return outcome;
    }
    const Outcome from_grid = grid.Download(library, game, Online::SteamGridDbKey(), now);
    if (grid.TakeRefused()) {
        Toast("SteamGridDB Refused the Key");
    }
    return from_grid;
}

// PSXR online: asks for the covers it lacks at once, with the new key.
void CoverFeed::DoGridKey() {
    library.UseGrid(!Online::SteamGridDbKey().empty());
    library.ForgetGridMissing();
    std::scoped_lock lock{mutex};
    wanted = true;
    stopped = false;
    cv.notify_all();
}

/// Azahar's question, and where else the covers come from.
std::string CoverFeed::AskBody(std::size_t games, bool new_ones) const {
    std::string body = Common::CoverText::AskBody(games, new_ones);
    if (!Online::SteamGridDbKey().empty()) {
        body += " Box art it doesn't have comes from SteamGridDB.";
    }
    return body;
}

// Azahar's FrameGames (frame_games.cpp), on the feed's thread.

void CoverFeed::Republish() {
    std::scoped_lock out{publishing};
    GamesList newest;
    {
        std::scoped_lock lock{mutex};
        newest = last;
    }
    publish(Dress(newest));
}

bool CoverFeed::GameOfPath(const std::string& path, Game* game) {
    GamesList list;
    {
        std::scoped_lock lock{mutex};
        list = last;
    }
    if (!list) {
        return false;
    }
    for (const GameEntry& listed : list->games) {
        if (listed.path == path && Covered(listed.system)) {
            GameEntry e = listed;
            if (e.key == 0) {
                e.key = KeyOf(e.system, e.file_name);
            }
            *game = GameOf(e);
            return true;
        }
    }
    return false;
}

void CoverFeed::Toast(const std::string& text) {
    ShellHooks hooks;
    {
        std::scoped_lock lock{g_live_mutex};
        hooks = g_hooks;
    }
    VR_LOG_INFO("covers: toast \"%s\"", text.c_str());
    if (hooks.toast) {
        hooks.toast(text);
    }
}

void CoverFeed::Confirm(const std::string& body, std::function<void(bool)> answer) {
    namespace Text = Common::CoverText;
    ShellHooks hooks;
    {
        std::scoped_lock lock{g_live_mutex};
        hooks = g_hooks;
    }
    VR_LOG_INFO("covers: asks \"%s\" \"%s\"", Text::kAskTitle, body.c_str());
    if (hooks.confirm) {
        hooks.confirm(Text::kAskTitle, body, Text::kAskYes, Text::kAskNo, std::move(answer));
    }
}

// FrameGames::ToggleFavourite
void CoverFeed::DoFavourite(const std::string& path) {
    Game game;
    if (!GameOfPath(path, &game) || game.key == 0) {
        return;
    }
    bool now_on = false;
    {
        std::scoped_lock lock{mutex};
        now_on = favourites.insert(game.key).second;
        if (!now_on) {
            favourites.erase(game.key);
        }
    }
    SaveFavourites();
    VR_LOG_INFO("covers: %s: %s Favourites", game.stem.c_str(), now_on ? "in" : "out of");
    Republish();
}

// FrameGames::Listed: the scan's games that could have a cover, new to the library, wait to be
// asked about (NewGames); the rest are known from now.
void CoverFeed::DoScanned(const GamesList& list) {
    if (!list) {
        return;
    }
    std::vector<NewGames::Listed> listed;
    for (const GameEntry& listed_entry : list->games) {
        if (!Covered(listed_entry.system)) {
            continue;
        }
        GameEntry e = listed_entry;
        if (e.key == 0) {
            e.key = KeyOf(e.system, e.file_name);
        }
        listed.push_back({e.path, GameOf(e)});
    }
    new_games.Scanned(listed, library, std::time(nullptr));
    AskForNewGames();
}

// FrameGames::AskForNewGames: Download Thumbnails? for them, not while a game runs, not without
// a network, and not when Download Game Covers is on (they come by themselves then).
void CoverFeed::AskForNewGames() {
    namespace Text = Common::CoverText;
    const auto games = new_games.Take(library, {.automatic = store.GetBool(kDownloadKey, false),
                                                .running = g_running.load(),
                                                .online = NetworkUp(),
                                                .time = std::time(nullptr)});
    if (games.empty()) {
        return;
    }
    std::vector<Game> wanted_games;
    for (const auto& g : games) {
        wanted_games.push_back(g.game);
    }
    VR_LOG_INFO("covers: %zu new games could have a cover: asked", wanted_games.size());
    Confirm(AskBody(wanted_games.size(), true), [wanted_games](bool yes) {
        VR_LOG_INFO("covers: new games' Download Thumbnails?: %s", yes ? "Download" : "Not Now");
        if (!yes) {
            return;
        }
        PostLive([wanted_games](CoverFeed& f) { // StartDownload
            auto batch = std::make_shared<Batch>();
            batch->left = static_cast<int>(wanted_games.size());
            for (const Game& game : wanted_games) {
                f.fetches.push_back({game, Art::Box, false, batch});
            }
        });
    });
}

void CoverFeed::AskSoon() {
    std::scoped_lock lock{mutex};
    ask_at = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    cv.notify_all();
}

// FrameGames::UseOwnImage, after its dialog: kept, chosen, shown; or Azahar's toast.
void CoverFeed::DoOwn(const std::string& path, const std::string& png) {
    namespace Text = Common::CoverText;
    Game game;
    if (!GameOfPath(path, &game)) {
        return;
    }
    const std::string why = png.size() > kMaxOwnBytes ? std::string{"too large"}
                            : !IsPng(png)              ? std::string{"not an image"}
                                                       : library.SetOwn(game, png);
    if (!why.empty()) {
        VR_LOG_WARNING("covers: %s: own image: %s", game.stem.c_str(), why.c_str());
        Toast(why == "too large" ? Text::kOwnTooLarge : Text::kOwnNotImage);
        return;
    }
    VR_LOG_INFO("covers: %s: own image kept and shown (%zu bytes)", game.stem.c_str(), png.size());
    Republish();
}

// FrameGames::ChooseCover, NoCover, ResetCover
void CoverFeed::DoCover(const std::string& path, CoverAction action) {
    namespace Text = Common::CoverText;
    Game game;
    if (!GameOfPath(path, &game)) {
        return;
    }
    switch (action) {
    case CoverAction::None:
    case CoverAction::Reset:
        library.Choose(game, action == CoverAction::None ? Choice::None : Choice::Automatic);
        VR_LOG_INFO("covers: %s: %s", game.stem.c_str(),
                    action == CoverAction::None ? "No Cover" : "Reset Cover");
        Republish();
        return;
    case CoverAction::Own: // the host's dialog reads it (UseOwnImage); none here (menu_rows.cpp)
        VR_LOG_WARNING("covers: Use My Own Image has no picker here");
        return;
    default:
        break;
    }
    const Art art = action == CoverAction::Title  ? Art::Title
                    : action == CoverAction::Snap ? Art::Snap
                                                  : Art::Box;
    if (library.Has(game, art)) {
        library.Choose(game, ChoiceFor(art));
        VR_LOG_INFO("covers: %s: the %s kept is shown", game.stem.c_str(),
                    art == Art::Title ? "title screen" : art == Art::Snap ? "screenshot" : "box art");
        Republish();
        return;
    }
    if (game.key == 0 || !Askable(game.system, game.stem) ||
        (library.KnownMissing(game, art, std::time(nullptr)) &&
         (art != Art::Box || Online::SteamGridDbKey().empty() ||
          library.GridKnownMissing(game, std::time(nullptr))))) { // it has none: not asked for
        Toast(Text::kNoneFound);
        return;
    }
    const auto start = [game, art](bool yes) {
        if (yes) {
            PostLive([game, art](CoverFeed& f) {
                auto batch = std::make_shared<Batch>();
                batch->left = 1;
                f.fetches.push_back({game, art, true, batch});
            });
        }
    };
    if (store.GetBool(kDownloadKey, false)) {
        start(true);
    } else {
        Confirm(AskBody(1, false), start);
    }
}

// FrameGames::DownloadThumbnails and StartDownload
void CoverFeed::DoDownload(const std::vector<std::string>& paths) {
    namespace Text = Common::CoverText;
    std::vector<Game> wanted_games;
    const std::time_t now = std::time(nullptr);
    for (const std::string& path : paths) {
        Game game;
        if (GameOfPath(path, &game) && library.Wanted(game, now)) {
            wanted_games.push_back(game);
        }
    }
    VR_LOG_INFO("covers: Download Thumbnails: %zu of %zu games could have one",
                wanted_games.size(), paths.size());
    if (wanted_games.empty()) {
        Toast(Text::kNothingToAsk);
        return;
    }
    Confirm(AskBody(wanted_games.size(), false), [wanted_games](bool yes) {
        if (!yes) {
            return;
        }
        PostLive([wanted_games](CoverFeed& f) {
            auto batch = std::make_shared<Batch>();
            batch->left = static_cast<int>(wanted_games.size());
            for (const Game& game : wanted_games) {
                f.fetches.push_back({game, Art::Box, false, batch});
            }
        });
    });
}

void CoverFeed::RunFetch(const Fetch& fetch) {
    namespace Text = Common::CoverText;
    bool got = false;
    if (!fetch.batch || !fetch.batch->stopped) {
        const Outcome outcome = FetchArt(fetch.game, fetch.art);
        VR_LOG_INFO("covers: %s (asked for): %s", fetch.game.stem.c_str(),
                    outcome == Outcome::Got        ? "got"
                    : outcome == Outcome::NotThere ? "not there"
                    : outcome == Outcome::Stop     ? "failed, no more this time"
                                                   : "failed");
        got = outcome == Outcome::Got;
        if (outcome == Outcome::Stop && fetch.batch) {
            fetch.batch->stopped = true;
        }
        if (got && fetch.choose) {
            library.Choose(fetch.game, ChoiceFor(fetch.art));
        }
    }
    if (got) {
        Republish();
    }
    if (fetch.batch) {
        fetch.batch->found += got ? 1 : 0;
        if (--fetch.batch->left == 0) {
            Toast(fetch.batch->found > 0 ? Text::Downloaded(fetch.batch->found)
                  : fetch.batch->stopped ? std::string(Text::kUnreachable)
                                         : std::string(Text::kNoneFound));
        }
    }
}

void CoverFeed::LoadFavourites() {
    std::ifstream in(dir + "favourites.txt");
    std::string line;
    std::scoped_lock lock{mutex};
    while (std::getline(in, line)) {
        if (!line.empty()) {
            favourites.insert(std::strtoull(line.c_str(), nullptr, 16));
        }
    }
}

void CoverFeed::SaveFavourites() {
    std::set<uint64_t> keys;
    {
        std::scoped_lock lock{mutex};
        keys = favourites;
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string file = dir + "favourites.txt";
    {
        std::ofstream out(file + ".new", std::ios::trunc);
        char hex[20];
        for (const uint64_t key : keys) {
            std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(key));
            out << hex << '\n';
        }
    }
    fs::rename(file + ".new", file, ec);
}

} // namespace PSXR::VR::Covers
