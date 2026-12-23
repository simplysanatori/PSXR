// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Azahar VR's undo of a mod or texture pack after the game closed unexpectedly: when its
// core/mods/crash_guard.h (src/vr_shared, as it is) marks and clears, for PSXR's games. Azahar's
// half is citra_qt/frame_crash_guard.cpp; here without Qt, for the mods service.
//
// A mod or pack installed or turned on is new for its game until a clean run with it: 60 seconds of
// the game running (not paused), or a normal stop. A run that ended any other way leaves its
// marker, and Crashed hands those items over at the game's next start, to be turned off before the
// core opens it. PSXR's codes and settings reach the running game at once (Azahar's mods wait for
// the next start), so TurnedOn can watch an item from now on.

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "core/mods/crash_guard.h"

namespace PSXR::VR::Mods {

class CrashWatch {
public:
    using Item = ::Mods::CrashGuard::Item;
    static constexpr double kCleanAfterS = 60.0; ///< Azahar's: a run this long is a clean run
    static constexpr double kNoticeAfterS = 2.0; ///< Azahar's: the notice once it ran this long

    /// Where the markers go; before anything else ("" keeps nothing).
    void SetDir(const std::string& dir);

    /// Before the core opens the game: what its last run left marked, no longer new. The caller
    /// turns them off, then calls Started; Notice is due once the game has run for 2 s.
    std::vector<Item> Crashed(const std::string& console, const std::string& key);
    /// Whether the game has a new item of the kind (Started's `active` needs that kind's list).
    bool HasNew(const std::string& console, const std::string& key, Item::Kind kind) const;
    /// The game starts with `active` on; `notice`: something was turned off, the player is told.
    void Started(const std::string& console, const std::string& key,
                 const std::vector<Item>& active, bool notice);
    /// The running game started again in place: everything on is in now.
    void Restarted(const std::vector<Item>& active);
    /// Installed or turned on for the game; `now`: the running game has it already.
    void TurnedOn(const std::string& console, const std::string& key, const Item& item, bool now);
    void TurnedOff(const std::string& console, const std::string& key, Item::Kind kind,
                   const std::string& id);
    /// The core reported an error: the stop that follows is not a clean run.
    void Failed();
    /// The game stopped: a clean run, unless Failed came first.
    void Stopped();

    /// The game drew a frame (any thread).
    void Frame() { frames.fetch_add(1, std::memory_order_relaxed); }
    /// Something waits for the game's running time: call Tick about once a second.
    bool Watching() const;
    /// `seconds` since the last call; they count when the game drew meanwhile. True once, when the
    /// notice is due.
    bool Tick(double seconds);

private:
    void Arm(const std::vector<Item>& active); ///< under `mutex`

    mutable std::mutex mutex;
    std::string dir;
    uint64_t title = 0; ///< the running game (0 none)
    std::vector<Item> armed;
    bool failed = false;
    bool notice_due = false;
    double ran_armed = 0.0, ran_notice = 0.0;
    std::atomic<uint64_t> frames{0};
    uint64_t seen_frames = 0;
};

/// The guard names a game by a number (the 3DS's title id): console and key, hashed (FNV-1a).
uint64_t CrashTitle(const std::string& console, const std::string& key);

} // namespace PSXR::VR::Mods
