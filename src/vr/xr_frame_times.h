// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR menu-perf: the XR thread's own time each frame, for the per-second log line: its work
// (xrWaitFrame back to xrEndFrame back), the part of it the shell and the overlays' uploads take
// (the menu, the beams), the longest time from xrEndFrame back to the next xrWaitFrame call
// (events, the log), how many frames went over a budget, and the refreshes that got no new frame
// (the predicted display times step by more than one period: the loop was late). No OpenXR calls;
// the XR thread only.

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace PSXR::VR {

class XrFrameTimes {
public:
    /// A frame over this much work counts as over budget (2 ms: a 120 Hz frame's share).
    static constexpr int64_t kBudgetNs = 2'000'000;

    /// One frame: its work, hooks and the time before its xrWaitFrame call (ns), its predicted
    /// display time and period.
    void Add(int64_t work_ns, int64_t hooks_ns, int64_t gap_ns, int64_t display_time,
             int64_t period_ns) {
        gap_max = std::max(gap_max, gap_ns);
        work.push_back(work_ns);
        hooks.push_back(hooks_ns);
        over += work_ns > kBudgetNs ? 1u : 0u;
        if (last_display != 0 && period_ns > 0 && display_time > last_display) {
            const int64_t steps = (display_time - last_display + period_ns / 2) / period_ns;
            missed += steps > 1 ? static_cast<uint32_t>(steps - 1) : 0u;
            missed_total += steps > 1 ? static_cast<uint64_t>(steps - 1) : 0u;
        }
        last_display = display_time;
    }

    /// The line for the frames since the last one, and a new count.
    std::string TakeLine() {
        char text[320];
        std::snprintf(text, sizeof(text),
                      "frame work p50/p95/max %.2f/%.2f/%.2f ms, shell and overlays "
                      "p50/p95/max %.2f/%.2f/%.2f ms, between frames max %.2f ms, %u over %.0f "
                      "ms, %u missed refreshes (%llu in all)",
                      Ms(work, 50), Ms(work, 95), Ms(work, 100), Ms(hooks, 50), Ms(hooks, 95),
                      Ms(hooks, 100), static_cast<double>(gap_max) / 1e6, over, kBudgetNs / 1e6,
                      missed, static_cast<unsigned long long>(missed_total));
        gap_max = 0;
        work.clear();
        hooks.clear();
        over = 0;
        missed = 0;
        return text;
    }

    uint64_t MissedTotal() const {
        return missed_total;
    }

private:
    static double Ms(std::vector<int64_t>& v, int percent) {
        if (v.empty()) {
            return 0.0;
        }
        const size_t i = std::min(v.size() - 1, v.size() * static_cast<size_t>(percent) / 100);
        std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(i), v.end());
        return static_cast<double>(v[i]) / 1e6;
    }

    std::vector<int64_t> work, hooks;
    uint32_t over = 0, missed = 0;
    uint64_t missed_total = 0;
    int64_t last_display = 0;
    int64_t gap_max = 0;
};

} // namespace PSXR::VR
