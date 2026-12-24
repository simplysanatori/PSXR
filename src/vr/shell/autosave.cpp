// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-controls: Azahar VR's core/autosave.cpp rules (c00087c07), for PSXR's files.

#include "vr/shell/autosave.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <utility>

#include "vr/calendar.h"

namespace PSXR::VR::Autosave {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kStateExt = ".state";
constexpr std::string_view kThumbExt = ".png";
constexpr std::size_t kStampLen = 15; // "20261112-101405"

bool EndsWith(std::string_view s, std::string_view end) {
    return s.size() >= end.size() && s.substr(s.size() - end.size()) == end;
}

bool IsStamp(std::string_view s) {
    if (s.size() != kStampLen || s[8] != '-') {
        return false;
    }
    for (std::size_t i = 0; i < s.size(); i++) {
        if (i != 8 && (s[i] < '0' || s[i] > '9')) {
            return false;
        }
    }
    return true;
}

/// "<prefix><stamp><ext>": the prefix ("<key>."), or "" when the name is not an autosave's.
std::string KeyOf(std::string_view name, std::string_view ext) {
    if (!EndsWith(name, ext) || name.size() < ext.size() + kStampLen + 1) {
        return {};
    }
    const std::string_view stem = name.substr(0, name.size() - ext.size());
    const std::string_view stamp = stem.substr(stem.size() - kStampLen);
    if (!IsStamp(stamp) || stem[stem.size() - kStampLen - 1] != '.') {
        return {};
    }
    return std::string(stem.substr(0, stem.size() - kStampLen));
}

/// The stamp of a name KeyOf took (UTC) in Unix seconds.
int64_t StampTime(std::string_view name) {
    const std::string_view stem = name.substr(0, name.size() - kStateExt.size());
    const std::string s(stem.substr(stem.size() - kStampLen));
    std::tm tm{};
    tm.tm_year = std::stoi(s.substr(0, 4)) - 1900;
    tm.tm_mon = std::stoi(s.substr(4, 2)) - 1;
    tm.tm_mday = std::stoi(s.substr(6, 2));
    tm.tm_hour = std::stoi(s.substr(9, 2));
    tm.tm_min = std::stoi(s.substr(11, 2));
    tm.tm_sec = std::stoi(s.substr(13, 2));
    return static_cast<int64_t>(Calendar::FromUtc(tm));
}

void Remove(const fs::path& p) {
    std::error_code ec;
    fs::remove(p, ec);
}

std::tm LocalTm(int64_t unix_seconds) {
    const std::time_t t = static_cast<std::time_t>(unix_seconds);
    return Calendar::Local(t);
}

/// Days since 1970-01-01 of a civil date (Howard Hinnant's days_from_civil).
int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

int64_t LocalDay(int64_t unix_seconds) {
    const std::tm tm = LocalTm(unix_seconds);
    return DaysFromCivil(tm.tm_year + 1900, static_cast<unsigned>(tm.tm_mon + 1),
                         static_cast<unsigned>(tm.tm_mday));
}

std::string Format(int64_t unix_seconds, const char* f) {
    const std::tm tm = LocalTm(unix_seconds);
    char text[64];
    std::strftime(text, sizeof(text), f, &tm);
    return text;
}

} // namespace

int ClampEvery(int minutes) {
    return EveryAt(EveryIndex(minutes));
}

int ClampKeep(int keep) {
    return std::clamp(keep, kKeepMin, kKeepMax);
}

int EveryIndex(int minutes) {
    int best = 0;
    for (int i = 1; i < static_cast<int>(kEveryMinutes.size()); i++) {
        const auto d = [&](int j) {
            return std::abs(kEveryMinutes[static_cast<std::size_t>(j)] - minutes);
        };
        if (d(i) < d(best)) {
            best = i;
        }
    }
    return best;
}

int EveryAt(int index) {
    return kEveryMinutes[static_cast<std::size_t>(
        std::clamp(index, 0, static_cast<int>(kEveryMinutes.size()) - 1))];
}

const char* ReasonName(Reason reason) {
    switch (reason) {
    case Reason::Timer:
        return "timer";
    case Reason::MenuOpen:
        return "menu opened";
    case Reason::Quit:
        return "quit";
    }
    return "?";
}

// ---- Files ----------------------------------------------------------------------------------

std::string Dir(const std::string& states_dir) {
    std::string dir = states_dir;
    if (!dir.empty() && dir.back() != '/') {
        dir += '/';
    }
    return dir + "autosave/";
}

std::string Prefix(const std::string& key) {
    return key + ".";
}

std::string PathFor(const std::string& dir, const std::string& key, int64_t unix_seconds) {
    const std::time_t t = static_cast<std::time_t>(unix_seconds);
    const std::tm tm = Calendar::Utc(t);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    return dir + Prefix(key) + stamp + std::string(kStateExt);
}

std::string MenuPathFor(const std::string& dir, const std::string& key) {
    return dir + Prefix(key) + std::string(kMenuOpenName) + std::string(kStateExt);
}

std::string ThumbPathFor(const std::string& state_path) {
    std::string p = state_path;
    if (EndsWith(p, kStateExt)) {
        p.resize(p.size() - kStateExt.size());
    }
    return p + std::string(kThumbExt);
}

int64_t FileTime(const std::string& path) {
    std::error_code ec;
    const auto t = fs::last_write_time(path, ec);
    if (ec) {
        return 0;
    }
    const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        t - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return static_cast<int64_t>(std::chrono::system_clock::to_time_t(sys));
}

std::vector<Entry> List(const std::string& dir, const std::string& key) {
    const std::string prefix = Prefix(key);
    const std::string menu_name = prefix + std::string(kMenuOpenName) + std::string(kStateExt);
    std::vector<std::pair<Entry, std::string>> found; // the entry, its name
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        const std::string name = e.path().filename().string();
        const bool menu = name == menu_name;
        if ((!menu && KeyOf(name, kStateExt) != prefix) || !e.is_regular_file(ec)) {
            continue;
        }
        Entry entry;
        entry.path = e.path().string();
        const std::string thumb = ThumbPathFor(entry.path);
        entry.thumb = fs::exists(thumb, ec) ? thumb : std::string{};
        entry.time = menu ? FileTime(entry.path) : StampTime(name);
        entry.menu = menu;
        found.emplace_back(std::move(entry), name);
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return a.first.time != b.first.time ? a.first.time > b.first.time : a.second > b.second;
    });
    std::vector<Entry> out;
    out.reserve(found.size());
    for (auto& [entry, name] : found) {
        out.push_back(std::move(entry));
    }
    return out;
}

std::size_t Prune(const std::string& dir, const std::string& key, int keep) {
    keep = ClampKeep(keep);
    std::vector<Entry> all = List(dir, key);
    std::erase_if(all, [](const Entry& e) { return e.menu; }); // not one of the rotation
    std::size_t removed = 0;
    for (std::size_t i = static_cast<std::size_t>(keep); i < all.size(); i++) {
        Remove(all[i].path);
        Remove(ThumbPathFor(all[i].path));
        removed++;
    }
    // Pictures whose state is gone.
    const std::string prefix = Prefix(key);
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        const std::string name = e.path().filename().string();
        if (KeyOf(name, kThumbExt) == prefix) {
            const std::string p = e.path().string();
            if (!fs::exists(p.substr(0, p.size() - kThumbExt.size()) + std::string(kStateExt), ec)) {
                Remove(e.path());
            }
        }
    }
    return removed;
}

std::string EntryId(const Entry& entry) {
    return fs::path(entry.path).filename().string() + "@" + std::to_string(entry.time);
}

int FindEntry(const std::vector<Entry>& entries, const std::string& id) {
    for (std::size_t i = 0; i < entries.size(); i++) {
        if (!id.empty() && EntryId(entries[i]) == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::vector<Entry> Shown(std::vector<Entry> all, int keep) {
    keep = ClampKeep(keep);
    std::vector<Entry> out;
    int rotation = 0;
    for (auto& e : all) {
        if (e.menu || rotation++ < keep) {
            out.push_back(std::move(e));
        }
    }
    return out;
}

// ---- When ------------------------------------------------------------------------------------

void Scheduler::Boot(int64_t now_ms) {
    booted = true;
    boot_ms = now_ms;
    fired_any = false;
    play_ms = 0;
    ticked = false;
}

void Scheduler::Stop() {
    booted = false;
    play_ms = 0;
    ticked = false;
}

void Scheduler::Tick(int64_t now_ms, bool playing) {
    if (booted && playing && ticked) {
        // A long gap (the machine slept, a hitch) counts as at most two seconds.
        play_ms += std::clamp<int64_t>(now_ms - last_tick_ms, 0, 2000);
    }
    last_tick_ms = now_ms;
    ticked = true;
}

std::string Scheduler::Blocked(Reason reason, int64_t now_ms, const Gates& g) const {
    if (!booted || !g.game) {
        return "no game";
    }
    if (g.memory_low) { // PSXR next-memory: Azahar's memwarn: first, so the log says why; the
                        // quit's too (Stop Game)
        return "memory is almost full";
    }
    if (now_ms - boot_ms < grace) {
        return "the game started less than a minute ago";
    }
    if (fired_any && now_ms - last_fire_ms < throttle) {
        return "one was made less than a minute ago";
    }
    if (g.loading_state) {
        return "a state is being saved or loaded";
    }
    switch (reason) {
    case Reason::Timer:
        if (!g.playing || g.paused) {
            return "the game is paused";
        }
        if (!g.frames_recent) {
            return "the game is not running";
        }
        break;
    case Reason::MenuOpen:
        // Asked for as the menu opens, before the game pauses.
        if (!g.frames_recent) {
            return "the game is not running";
        }
        break;
    case Reason::Quit:
        // Closed from the menu or while paused: the paused game is a sound state too.
        if (!g.paused && !g.frames_recent) {
            return "the game is not running";
        }
        break;
    }
    return {};
}

void Scheduler::Fired(int64_t now_ms) {
    fired_any = true;
    last_fire_ms = now_ms;
    play_ms = 0;
}

// ---- Texts -----------------------------------------------------------------------------------

std::string Ago(int64_t then, int64_t now, int64_t then_day, int64_t now_day,
                const std::string& date_time) {
    const int64_t d = now - then;
    if (d < 60) {
        return "Just Now"; // a clock set back counts as now too
    }
    if (d < 3600) {
        const int64_t m = d / 60;
        return m == 1 ? std::string("1 Minute Ago") : std::to_string(m) + " Minutes Ago";
    }
    if (then_day == now_day) {
        const int64_t h = d / 3600;
        return h == 1 ? std::string("1 Hour Ago") : std::to_string(h) + " Hours Ago";
    }
    if (then_day + 1 == now_day) {
        return "Yesterday";
    }
    return date_time;
}

std::string AgoLocal(int64_t then, int64_t now) {
    return Ago(then, now, LocalDay(then), LocalDay(now), LocalDateTime(then));
}

std::string ScopeToast(bool on, std::string_view title) {
    // Cut by characters (UTF-8 sequences kept whole), trailing spaces dropped before the dots.
    std::string name;
    std::size_t chars = 0, i = 0;
    while (i < title.size() && chars < kScopeTitleMax) {
        const auto c = static_cast<unsigned char>(title[i]);
        const std::size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        name.append(title.substr(i, n));
        i += n;
        chars++;
    }
    if (i < title.size()) {
        while (!name.empty() && name.back() == ' ') {
            name.pop_back();
        }
        name += "...";
    }
    if (name.empty()) {
        name = "This Game";
    }
    return std::string("Autosave ") + (on ? "On" : "Off") + " for " + name;
}

std::string UndoText(int slot, int64_t time) {
    const std::string what = slot < 0    ? std::string("Autosave")
                             : slot == 0 ? std::string("Quick Save")
                                         : "Slot " + std::to_string(slot);
    return what + " Loaded: " + LocalTime(time);
}

std::string LocalDateTime(int64_t unix_seconds) {
    return Format(unix_seconds, "%Y-%m-%d %H:%M");
}

std::string LocalTime(int64_t unix_seconds) {
    return Format(unix_seconds, "%H:%M");
}

std::string FailureNotice::Show(int64_t now_ms) {
    if (shown && now_ms - last_ms < kFailureToastGapMs) {
        return {};
    }
    shown = true;
    last_ms = now_ms;
    return "Couldn't Autosave";
}

// ---- The card's picture ------------------------------------------------------------------------

std::vector<uint8_t> Fit(const std::vector<uint8_t>& rgba, int w, int h, int out_w, int out_h,
                         float aspect) {
    if (w <= 0 || h <= 0 || out_w <= 0 || out_h <= 0 ||
        rgba.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4) {
        return {};
    }
    // The box of its shape in out_w x out_h
    const double a = aspect > 0.0f ? aspect : static_cast<double>(w) / h;
    const double scale = std::min(static_cast<double>(out_w) / a, static_cast<double>(out_h));
    const int fw = std::clamp(static_cast<int>(a * scale + 0.5), 1, out_w);
    const int fh = std::clamp(static_cast<int>(scale + 0.5), 1, out_h);
    const int x0 = (out_w - fw) / 2;
    const int y0 = (out_h - fh) / 2;
    std::vector<uint8_t> out(static_cast<std::size_t>(out_w) * out_h * 4, 0);
    for (std::size_t i = 3; i < out.size(); i += 4) {
        out[i] = 255; // black, opaque
    }
    for (int y = 0; y < fh; y++) {
        const int sy0 = y * h / fh;
        const int sy1 = std::max(sy0 + 1, (y + 1) * h / fh);
        for (int x = 0; x < fw; x++) {
            const int sx0 = x * w / fw;
            const int sx1 = std::max(sx0 + 1, (x + 1) * w / fw);
            // At most 4 x 4 of the box's pixels, spread over it: a whole 4K box per pixel held the
            // core's thread tens of ms.
            const int ny = std::min(sy1 - sy0, 4);
            const int nx = std::min(sx1 - sx0, 4);
            uint32_t sum[3] = {0, 0, 0};
            uint32_t n = 0;
            for (int j = 0; j < ny; j++) {
                const int sy = sy0 + (2 * j + 1) * (sy1 - sy0) / (2 * ny);
                const uint8_t* row = rgba.data() + static_cast<std::size_t>(sy) * w * 4;
                for (int i = 0; i < nx; i++) {
                    const uint8_t* p = row + static_cast<std::size_t>(sx0 + (2 * i + 1) * (sx1 - sx0) / (2 * nx)) * 4;
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                    n++;
                }
            }
            uint8_t* o = out.data() + (static_cast<std::size_t>(y0 + y) * out_w + x0 + x) * 4;
            o[0] = static_cast<uint8_t>(sum[0] / n);
            o[1] = static_cast<uint8_t>(sum[1] / n);
            o[2] = static_cast<uint8_t>(sum[2] / n);
            o[3] = 255;
        }
    }
    return out;
}

} // namespace PSXR::VR::Autosave
