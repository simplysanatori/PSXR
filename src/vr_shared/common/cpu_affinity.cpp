// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include "common/cpu_affinity.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include <cstdlib>
#include <filesystem>
#include <sched.h>
#include <system_error>
#include <unistd.h>
#endif

#include <fmt/format.h>

#include "common/frame_test_switches.h"
#include "common/logging/log.h"

namespace Common::CpuAffinity {

namespace {
std::string g_note;

#if defined(__linux__) && !defined(__ANDROID__)
cpu_set_t g_start_mask;
int g_start_allowed = 0;
int g_online = 0;
bool g_recorded = false;
int g_state = -1; // 1 every CPU, 0 the start mask, -1 not known

void SetAll(cpu_set_t& set) {
    CPU_ZERO(&set);
    for (int i = 0; i < g_online; i++) {
        CPU_SET(i, &set);
    }
}

/// "0-4", "0,2-3"
std::string ListOf(const cpu_set_t& set) {
    std::string out;
    for (int i = 0; i < CPU_SETSIZE; i++) {
        if (!CPU_ISSET(i, &set)) {
            continue;
        }
        int j = i;
        while (j + 1 < CPU_SETSIZE && CPU_ISSET(j + 1, &set)) {
            j++;
        }
        if (!out.empty()) {
            out += ',';
        }
        out += j > i ? fmt::format("{}-{}", i, j) : fmt::format("{}", i);
        i = j;
    }
    return out;
}

/// Every thread of the process, so it takes effect at once.
bool SetEveryThread(const cpu_set_t& set) {
    bool ok = true;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/task", ec)) {
        const pid_t tid = static_cast<pid_t>(std::strtol(entry.path().filename().c_str(),
                                                         nullptr, 10));
        if (tid > 0 && sched_setaffinity(tid, sizeof(set), &set) != 0) {
            ok = false;
        }
    }
    return ok && !ec;
}
#endif
} // namespace

void WidenAtStart() {
#if defined(__linux__) && !defined(__ANDROID__)
    g_note.clear();
    g_recorded = false;
    g_state = -1;
    cpu_set_t now;
    CPU_ZERO(&now);
    if (sched_getaffinity(0, sizeof(now), &now) != 0) {
        return;
    }
    const long online = sysconf(_SC_NPROCESSORS_ONLN);
    if (online <= 0 || online > CPU_SETSIZE) {
        return;
    }
    g_start_mask = now;
    g_start_allowed = CPU_COUNT(&now);
    g_online = static_cast<int>(online);
    g_recorded = true;
    if (g_start_allowed >= online) {
        g_state = 1;
        return; // every CPU already
    }
    g_state = 0;
    if (Common::FrameTestSwitches::Value("AZAHARFRAME_CPU_AFFINITY") == "keep") {
        g_note = fmt::format("cpu: the session allows {} of {} CPUs; kept "
                             "(AZAHARFRAME_CPU_AFFINITY=keep)",
                             g_start_allowed, online);
        return;
    }
    cpu_set_t all;
    SetAll(all);
    if (sched_setaffinity(0, sizeof(all), &all) == 0) {
        g_state = 1;
        g_note = fmt::format("cpu: the session allowed {} of {} CPUs; widened to all {} "
                             "(AZAHARFRAME_CPU_AFFINITY=keep keeps them)",
                             g_start_allowed, online, online);
    } else {
        g_note = fmt::format("cpu: the session allows {} of {} CPUs; widening failed",
                             g_start_allowed, online);
    }
#endif
}

const std::string& StartNote() {
    return g_note;
}

bool Narrowed() {
#if defined(__linux__) && !defined(__ANDROID__)
    return g_recorded && g_start_allowed < g_online;
#else
    return false;
#endif
}

void Apply(bool all) {
#if defined(__linux__) && !defined(__ANDROID__)
    if (!Narrowed()) {
        return;
    }
    const std::string over =
        Common::FrameTestSwitches::Value("AZAHARFRAME_CPU_AFFINITY").value_or("");
    if (over == "keep") {
        all = false;
    } else if (over == "all") {
        all = true;
    }
    const int want = all ? 1 : 0;
    if (g_state == want) {
        return;
    }
    cpu_set_t set;
    if (all) {
        SetAll(set);
    } else {
        set = g_start_mask;
    }
    if (!SetEveryThread(set)) {
        LOG_WARNING(Frontend, "cpu: setting the CPUs failed for some threads");
    }
    g_state = want;
    if (all) {
        LOG_INFO(Frontend, "cpu: all {} CPUs", g_online);
    } else {
        LOG_INFO(Frontend, "cpu: the session's CPUs {}", ListOf(g_start_mask));
    }
#else
    (void)all;
#endif
}

} // namespace Common::CpuAffinity
