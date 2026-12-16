// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-controls: Azahar VR's autosave (core/autosave.h) for PSXR: save states made on their
// own, every few minutes of play, when the VR menu opens and when the game is closed (the
// VR/autosave* settings, per game). Each is a file of its own in <states>/autosave/, never a slot
// or the quick save. A game keeps `keep` of them, the oldest go; the menu-open one is a file of
// its own, replaced each time and not counted. Beside each, the game's picture as a PNG for the
// Load State card. Loading one (or a slot) first saves the moment before (Undo Load).
//
// The files, the trigger rules (Scheduler) and the texts, as Azahar's: no core, no XR; tested on
// their own (tests/autosave_test.cpp). The shell (vr_shell.cpp) asks the core.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace PSXR::VR::Autosave {

/// Every's choices, in minutes (Azahar's kEveryMinutes).
inline constexpr std::array<int, 5> kEveryMinutes{1, 2, 5, 10, 15};
inline constexpr int kKeepMin = 1;
inline constexpr int kKeepMax = 10;
/// At most one autosave a minute, whatever asks for it.
inline constexpr int64_t kThrottleMs = 60'000;
/// None in the first minute after a game starts.
inline constexpr int64_t kBootGraceMs = 60'000;
/// The menu-open autosave's name after the game's prefix: one file, replaced each time.
inline constexpr std::string_view kMenuOpenName = "menu";
/// A game title in ScopeToast is cut to this many characters ("...").
inline constexpr std::size_t kScopeTitleMax = 24;
/// At most one "Couldn't Autosave" toast in this long.
inline constexpr int64_t kFailureToastGapMs = 180'000;
/// The Load State card's picture (Azahar's 200 x 120: 5:3, another shape centred on black).
inline constexpr int kThumbW = 200;
inline constexpr int kThumbH = 120;

/// The nearest of kEveryMinutes to `minutes` (an edited settings file may hold anything).
int ClampEvery(int minutes);
int ClampKeep(int keep);
/// The index of `minutes` in kEveryMinutes (the slider's stop), and back.
int EveryIndex(int minutes);
int EveryAt(int index);

enum class Reason : uint8_t {
    Timer,    ///< Every minutes of play
    MenuOpen, ///< the VR menu opened
    Quit,     ///< the game was closed (Close Game, View held, another game played)
};
const char* ReasonName(Reason reason);

// ---- Files ----------------------------------------------------------------------------------

/// `<states>/autosave/` (ends with a separator).
std::string Dir(const std::string& states_dir);
/// The name every autosave of a game starts with: "<key>.".
std::string Prefix(const std::string& key);
/// A new autosave's file: `<dir><key>.<YYYYMMDD-HHMMSS>.state` (UTC, so names sort by time).
std::string PathFor(const std::string& dir, const std::string& key, int64_t unix_seconds);
/// The menu-open autosave's file: `<dir><key>.menu.state`.
std::string MenuPathFor(const std::string& dir, const std::string& key);
/// Its picture: the same name with ".png".
std::string ThumbPathFor(const std::string& state_path);

struct Entry {
    std::string path;  ///< the .state
    std::string thumb; ///< the .png ("" when there is none)
    int64_t time = 0;  ///< Unix seconds: the stamp in its name, the menu one's file time
    bool menu = false; ///< the menu-open autosave (MenuPathFor)
};

/// A game's autosaves, newest first (by time, then the name), the menu-open one among them.
std::vector<Entry> List(const std::string& dir, const std::string& key);
/// Deletes all but the newest `keep` of the rotation and their pictures (the menu-open one is
/// not counted and stays); returns how many went. Pictures with no state beside them go too.
std::size_t Prune(const std::string& dir, const std::string& key, int keep);
/// An autosave's identity as a list showed it: its file name and its time
/// ("SLUS-21207.menu.state@1794000000"). The menu-open one's file is replaced each time.
std::string EntryId(const Entry& entry);
/// The entry with that identity, or -1 (gone, or replaced since the list was drawn).
int FindEntry(const std::vector<Entry>& entries, const std::string& id);
/// What a list shows: the menu-open one and the newest `keep` of the rest, newest first.
std::vector<Entry> Shown(std::vector<Entry> all, int keep);
/// A file's last write time in Unix seconds (0 when it isn't there).
int64_t FileTime(const std::string& path);

// ---- When ------------------------------------------------------------------------------------

/// What must be true for any autosave (the shell reads it from the running core).
struct Gates {
    bool game = false;          ///< a game runs
    bool playing = false;       ///< it runs, not paused
    bool paused = false;        ///< it is paused (the VR menu, the desktop's Pause)
    bool frames_recent = false; ///< it made a frame in the last second
    bool loading_state = false; ///< a state is being saved or loaded
    /// PSXR next-memory: Azahar's memwarn: almost at the memory limit (frame_xr/mem_watch.h
    /// Critical): writing a save state needs its state more for a moment and could get PSXR closed
    bool memory_low = false;
};

/// Azahar's Scheduler: when an autosave may happen, and why not ("" it may).
class Scheduler {
public:
    /// The throttle and the grace (kThrottleMs, kBootGraceMs; shorter only for tests).
    void SetTimes(int64_t throttle_ms, int64_t grace_ms) {
        throttle = throttle_ms;
        grace = grace_ms;
    }
    void Boot(int64_t now_ms); ///< a game started (`now_ms` any steady clock)
    void Stop();               ///< the game stopped
    /// About once a second: counts the time played since the last autosave.
    void Tick(int64_t now_ms, bool playing);
    /// The timer's autosave is due (played `every_ms` since the last one, or since the start).
    bool Due(int64_t every_ms) const {
        return booted && play_ms >= every_ms;
    }
    std::string Blocked(Reason reason, int64_t now_ms, const Gates& g) const;
    /// One was asked for now: the throttle and the play time start again.
    void Fired(int64_t now_ms);
    bool Booted() const {
        return booted;
    }
    int64_t PlayMs() const {
        return play_ms;
    }

private:
    int64_t throttle = kThrottleMs;
    int64_t grace = kBootGraceMs;
    bool booted = false;
    int64_t boot_ms = 0;
    int64_t last_fire_ms = 0;
    bool fired_any = false;
    int64_t play_ms = 0;
    int64_t last_tick_ms = 0;
    bool ticked = false;
};

// ---- Texts -----------------------------------------------------------------------------------

/// "Just Now", "1 Minute Ago", "12 Minutes Ago", "1 Hour Ago", "3 Hours Ago", "Yesterday", then
/// `date_time`. `then_day` and `now_day`: their local calendar days.
std::string Ago(int64_t then, int64_t now, int64_t then_day, int64_t now_day,
                const std::string& date_time);
/// The same in the local time zone.
std::string AgoLocal(int64_t then, int64_t now);
/// The toast when the menu turns Autosave on or off in Per-Game scope: "Autosave On for Final
/// Fantasy III" ("Autosave Off for ..."), the title cut to kScopeTitleMax characters with "...",
/// "This Game" when there is none.
std::string ScopeToast(bool on, std::string_view title);
/// Undo Load's snackbar after a load: "Autosave Loaded: 10:22" (`slot` < 0), "Quick Save
/// Loaded: 10:22" (0), "Slot 3 Loaded: 10:22"; `time` the loaded state's.
std::string UndoText(int slot, int64_t time);
/// Local "YYYY-MM-DD hh:mm" (the menu's slot format) and "hh:mm".
std::string LocalDateTime(int64_t unix_seconds);
std::string LocalTime(int64_t unix_seconds);

/// "Couldn't Autosave", at most once every kFailureToastGapMs (a full disk fails every one).
class FailureNotice {
public:
    std::string Show(int64_t now_ms);

private:
    bool shown = false;
    int64_t last_ms = 0;
};

// ---- The card's picture ------------------------------------------------------------------------

/// `rgba` (w x h, rows top down) fit in out_w x out_h keeping its shape (`aspect`, width over
/// height as shown; 0: its pixels'), centred on black (Azahar's alt-core cards); box-filtered.
/// Empty when the picture is.
std::vector<uint8_t> Fit(const std::vector<uint8_t>& rgba, int w, int h, int out_w, int out_h,
                         float aspect = 0.0f);

} // namespace PSXR::VR::Autosave
