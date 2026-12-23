// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/crash_watch.h"

#include <algorithm>

#include "vr/log.h"

namespace PSXR::VR::Mods {

using ::Mods::CrashGuard::Guard;

uint64_t CrashTitle(const std::string& console, const std::string& key) {
    if (console.empty() || key.empty()) {
        return 0;
    }
    uint64_t h = 14695981039346656037ull;
    for (const char c : console + ":" + key) {
        h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    }
    return h ? h : 1;
}

void CrashWatch::SetDir(const std::string& d) {
    std::scoped_lock lock{mutex};
    dir = d;
}

std::vector<CrashWatch::Item> CrashWatch::Crashed(const std::string& console,
                                                  const std::string& key) {
    std::scoped_lock lock{mutex};
    const uint64_t t = CrashTitle(console, key);
    return dir.empty() || !t ? std::vector<Item>{} : Guard(dir).TakeCrashed(t);
}

bool CrashWatch::HasNew(const std::string& console, const std::string& key, Item::Kind kind) const {
    std::scoped_lock lock{mutex};
    const uint64_t t = CrashTitle(console, key);
    if (dir.empty() || !t) {
        return false;
    }
    const std::vector<Item> items = Guard(dir).New(t);
    return std::any_of(items.begin(), items.end(), [&](const Item& i) { return i.kind == kind; });
}

void CrashWatch::Arm(const std::vector<Item>& active) {
    armed = Guard(dir).Arm(title, active);
    ran_armed = 0.0;
    seen_frames = frames.load();
    if (!armed.empty()) {
        VR_LOG_INFO("mods: crash guard: watching %d new mod(s) or pack(s) for %.0f s",
                    static_cast<int>(armed.size()), kCleanAfterS);
    }
}

void CrashWatch::Started(const std::string& console, const std::string& key,
                         const std::vector<Item>& active, bool notice) {
    std::scoped_lock lock{mutex};
    title = dir.empty() ? 0 : CrashTitle(console, key);
    failed = false;
    armed.clear();
    notice_due = notice && title != 0;
    ran_notice = 0.0;
    if (title) {
        Arm(active);
    }
}

void CrashWatch::Restarted(const std::vector<Item>& active) {
    std::scoped_lock lock{mutex};
    if (title) {
        Arm(active);
    }
}

void CrashWatch::TurnedOn(const std::string& console, const std::string& key, const Item& item,
                          bool now) {
    std::scoped_lock lock{mutex};
    const uint64_t t = CrashTitle(console, key);
    if (dir.empty() || !t) {
        return;
    }
    Guard(dir).NoteOn(t, item);
    if (now && t == title) {
        std::vector<Item> active = armed;
        active.push_back(item);
        Arm(active);
    }
}

void CrashWatch::TurnedOff(const std::string& console, const std::string& key, Item::Kind kind,
                           const std::string& id) {
    std::scoped_lock lock{mutex};
    const uint64_t t = CrashTitle(console, key);
    if (dir.empty() || !t) {
        return;
    }
    Guard guard(dir);
    guard.NoteOff(t, kind, id);
    if (t == title && std::erase_if(armed, [&](const Item& i) { return i.kind == kind && i.id == id; })) {
        armed = guard.Arm(title, armed); // the marker without it; the others' time goes on
    }
}

void CrashWatch::Failed() {
    std::scoped_lock lock{mutex};
    failed = true;
}

void CrashWatch::Stopped() {
    std::scoped_lock lock{mutex};
    if (title && !armed.empty()) {
        if (failed) {
            VR_LOG_INFO("mods: crash guard: the game stopped after an error; the mark stays");
        } else {
            Guard(dir).Clean(title);
            VR_LOG_INFO("mods: crash guard: clean stop, the new mods stay on");
        }
    }
    title = 0;
    armed.clear();
    failed = false;
    notice_due = false;
}

bool CrashWatch::Watching() const {
    std::scoped_lock lock{mutex};
    return title && (!armed.empty() || notice_due);
}

bool CrashWatch::Tick(double seconds) {
    std::scoped_lock lock{mutex};
    const uint64_t drawn = frames.load();
    const bool ran = drawn != seen_frames;
    seen_frames = drawn;
    if (!title || !ran) {
        return false;
    }
    if (!armed.empty()) {
        ran_armed += seconds;
        if (ran_armed >= kCleanAfterS) {
            Guard(dir).Clean(title);
            armed.clear();
            VR_LOG_INFO("mods: crash guard: %.0f s run, the new mods stay on", kCleanAfterS);
        }
    }
    if (notice_due) {
        ran_notice += seconds;
        if (ran_notice >= kNoticeAfterS) {
            notice_due = false;
            return true;
        }
    }
    return false;
}

} // namespace PSXR::VR::Mods
