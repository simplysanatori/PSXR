// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR covers: the Games tab's covers, as Azahar VR's citra_qt/frame_games gives them
// (AzaharVR c00087c07): each listed game's box art from the covers folder (frame_covers.h's
// Library), read once and made the tile's size (cover_art.h); with Download Game Covers on, the
// ones not there yet come from libretro-thumbnails, one at a time, off the menu's thread, and the
// list goes out again as each arrives. A game without one shows the tile's initials (games_tab.cpp).

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "frame_xr/menu/games_snapshot.h"
#include "vr/covers/frame_covers.h"
#include "vr/settings_keys.h"

namespace PSXR::VR {
class SettingsStore;
}

namespace PSXR::VR::Covers {

/// "Download Game Covers", off by default (Azahar's).
inline constexpr const char* kDownloadKey = Keys::kDownloadGameCovers;

/// A game's key for its covers and its favourite: Azahar's per-game key, from the file's name.
uint64_t KeyOf(Common::GameSystem system, const std::string& file_name);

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

private:
    FrameXr::Menu::GamesList Dress(const FrameXr::Menu::GamesList& list);
    std::shared_ptr<const FrameXr::Menu::GameIcon> CoverOf(const std::string& file);
    void Worker();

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
    std::thread thread;
};

} // namespace PSXR::VR::Covers
