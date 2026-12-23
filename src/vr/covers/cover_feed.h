// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR covers: the Games tab's covers, as Azahar VR's citra_qt/frame_games gives them
// (AzaharVR c00087c07): each listed game's box art from the covers folder (frame_covers.h's
// Library), read once and made the tile's size (cover_art.h); with Download Game Covers on, the
// ones not there yet come from libretro-thumbnails, one at a time, off the menu's thread, and the
// list goes out again as each arrives. A game without one shows the tile's initials (games_tab.cpp).

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <deque>
#include <set>
#include <vector>

#include "frame_xr/menu/games_snapshot.h"
#include "vr/covers/frame_covers.h"
#include "vr/covers/grid_covers.h"
#include "vr/settings_keys.h"

namespace PSXR::VR {
class SettingsStore;
}

namespace PSXR::VR::Covers {

/// "Download Game Covers", off by default (Azahar's).
inline constexpr const char* kDownloadKey = Keys::kDownloadGameCovers;

/// A game's key for its covers and its favourite: Azahar's per-game key, from the file's name.
uint64_t KeyOf(Common::GameSystem system, const std::string& file_name);

/// Azahar's GameCoverAction (frame_xr.h): Choose Another Cover's Box Art, Title Screen and
/// Screenshot, No Cover, Use My Own Image, Reset Cover.
enum class CoverAction { Box, Title, Snap, None, Own, Reset };

/// What the feed needs of the shell (Azahar's FrameGames hooks toast and confirm): a toast, and a
/// question over the menu with its answer.
struct ShellHooks {
    std::function<void(const std::string& text)> toast;
    std::function<void(const std::string& title, const std::string& body, const std::string& yes,
                       const std::string& no, std::function<void(bool yes)> answer)>
        confirm;
};
/// The shell's hooks (empty: none). Any thread.
void SetShellHooks(ShellHooks hooks);

/// A tile's Options and Settings' Download Thumbnails, for the feed there is (Azahar's
/// FrameGames::ToggleFavourite, ChooseCover, NoCover, ResetCover, DownloadThumbnails); done on its
/// thread. Any thread.
void ToggleFavourite(const std::string& path);
void ChooseCover(const std::string& path, CoverAction action);
void DownloadThumbnails(const std::vector<std::string>& paths);
/// PSXR next-files: Use My Own Image (FrameGames::UseOwnImage): `png`, the picture the host's
/// dialog read (PSXR's Window: decoded and kept as a PNG), becomes the game's own cover; a toast
/// if it can't.
void UseOwnImage(const std::string& path, const std::string& png);
/// PSXR next-files: a game runs or not (Azahar's FrameGames hooks.running_path and GameStopped):
/// the Download Thumbnails? for games a scan found waits while one runs, and is asked a second
/// after the game stops (not when another starts at once). Any thread.
void GameRunning(bool running);
/// PSXR online: SteamGridDB's key is another one: its missing games are looked for again.
void GridKeyChanged();

class CoverFeed {
public:
    using Publish = std::function<void(FrameXr::Menu::GamesList)>;
    /// `dir`: the covers folder, with its last '/'.
    CoverFeed(SettingsStore& store, std::string dir, Publish publish);
    ~CoverFeed();
    CoverFeed(const CoverFeed&) = delete;
    CoverFeed& operator=(const CoverFeed&) = delete;

    /// The library's list: dressed and passed on.
    void Listed(FrameXr::Menu::GamesList list);
    /// A job for the feed's thread (the free functions above).
    void Post(std::function<void(CoverFeed&)> job);

    void DoFavourite(const std::string& path);
    void DoCover(const std::string& path, CoverAction action);
    void DoDownload(const std::vector<std::string>& paths);
    void DoOwn(const std::string& path, const std::string& png);
    /// PSXR next-files: FrameGames::Listed's NewGames::Scanned and AskForNewGames.
    void DoScanned(const FrameXr::Menu::GamesList& list);
    void AskForNewGames();
    void DoGridKey(); ///< GridKeyChanged
    void AskSoon(); ///< GameStopped: AskForNewGames a second from now

private:
    struct Batch { ///< Azahar's CoverBatch: one toast when the last is done
        int left = 0, found = 0;
        bool stopped = false;
    };
    struct Fetch { ///< Azahar's CoverJob, asked for (not the automatic ones)
        Game game;
        Art art = Art::Box;
        bool choose = false;
        std::shared_ptr<Batch> batch;
    };
    FrameXr::Menu::GamesList Dress(const FrameXr::Menu::GamesList& list);
    std::shared_ptr<const FrameXr::Menu::GameIcon> CoverOf(const std::string& file);
    void Worker();
    void RunFetch(const Fetch& fetch);
    void Republish();
    /// Download's sources in turn: libretro-thumbnails, then SteamGridDB for a box it has not.
    Outcome FetchArt(const Game& game, Art art);
    std::string AskBody(std::size_t games, bool new_ones) const;
    bool GameOfPath(const std::string& path, Game* game);
    void LoadFavourites();
    void SaveFavourites();
    void Toast(const std::string& text);
    void Confirm(const std::string& body, std::function<void(bool)> answer);

    SettingsStore& store;
    Library library;
    Publish publish;
    int subscription = 0;
    std::mutex mutex;
    std::mutex publishing; ///< one list out at a time, the newest
    std::atomic_bool cancel{false}; ///< quitting: the request in flight stops
    std::condition_variable cv;
    FrameXr::Menu::GamesList last; ///< as the library gave it
    bool wanted = false, quit = false, stopped = false;
    /// by file: its time and the tile's picture (null: not readable)
    std::map<std::string, std::pair<int64_t, std::shared_ptr<const FrameXr::Menu::GameIcon>>> cache;
    std::string dir;
    std::deque<std::function<void(CoverFeed&)>> jobs; ///< mutex
    std::deque<Fetch> fetches;                        ///< the feed's thread only
    GridCovers grid; ///< the feed's thread only (PSXR online)
    std::set<uint64_t> favourites;                    ///< mutex; <dir>favourites.txt
    NewGames new_games; ///< the feed's thread only (PSXR next-files)
    std::optional<std::chrono::steady_clock::time_point> ask_at; ///< mutex: AskSoon's time
    std::thread thread;
};

} // namespace PSXR::VR::Covers
