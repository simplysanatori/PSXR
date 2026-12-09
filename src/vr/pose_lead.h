// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR imm-polish: how far ahead to locate the eyes a core draws a tracked frame for. The XR
// thread notes each set of eyes it hands out (the display time of the frame that located them,
// and the time they were located for) and each tracked picture it shows; a picture's eyes are
// found again by their exact values (a core sends back what it was given; a mono picture both
// eyes share has them at the point between, with the left eye's orientation). From the first
// display of each picture: its latency (the display time minus the display time of the frame that
// handed its eyes out) and its age (the display time minus the time they were located for: 0 when
// the lead was right). The lead is the median latency of the last kWindow pictures, in whole
// refreshes, at most kMaxLead. The XR thread only; no OpenXR calls.

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "vr/core_frame.h"

namespace PSXR::VR {

class PoseLead {
public:
    /// Latencies the lead is the median of.
    static constexpr std::size_t kWindow = 31;
    /// Fewer pictures than this measured: no lead yet.
    static constexpr std::size_t kMinSamples = 8;
    /// The most refreshes ahead the eyes are located: 67 ms at 120 Hz, my choice, not checked on a headset
    /// (how far ahead SteamVR's prediction still holds). PS2 DQ8 needs 15-17.
    static constexpr int64_t kMaxLead = 8;
    /// Ages kept per bin: -4 or less .. 8 or more refreshes.
    static constexpr int kAgeLo = -4, kAgeHi = 8;

    /// Eyes handed out: located at `from` (the frame's predicted display time) for `target`.
    void NoteHanded(int64_t from, int64_t target, const CoreFrame::EyeView eyes[2]) {
        Handed& h = handed[next];
        next = (next + 1) % handed.size();
        h.from = from;
        h.target = target;
        h.eye[0] = eyes[0];
        h.eye[1] = eyes[1];
        h.set = true;
    }

    /// A tracked picture shown at `display_time` with the eyes it was drawn for. True: its first
    /// display, and its eyes were found (`*age_out` the refreshes from the time they were located
    /// for, rounded).
    bool NoteShown(const CoreFrame::EyeView view[2], int64_t display_time, int64_t period,
                   int* age_out = nullptr) {
        if (period <= 0) {
            return false;
        }
        if (shown_set && SameEyes(view, last_shown)) {
            return false; // the same picture again
        }
        last_shown[0] = view[0];
        last_shown[1] = view[1];
        shown_set = true;
        const Handed* h = Find(view);
        if (!h) {
            s_unknown++;
            total_unknown++;
            return false;
        }
        const int64_t latency = display_time - h->from;
        latencies.push_back(latency);
        if (latencies.size() > kWindow) {
            latencies.erase(latencies.begin());
        }
        const int64_t age_ns = display_time - h->target;
        const int64_t age = (age_ns >= 0 ? age_ns + period / 2 : age_ns - period / 2) / period;
        const int bin = static_cast<int>(std::clamp<int64_t>(age, kAgeLo, kAgeHi)) - kAgeLo;
        s_ages[bin]++;
        total_ages[bin]++;
        s_pictures++;
        if (age_out) {
            *age_out = static_cast<int>(age);
        }
        return true;
    }

    /// Refreshes ahead of the frame's display time to locate the core's eyes for.
    int64_t LeadRefreshes(int64_t period) const {
        if (latencies.size() < kMinSamples || period <= 0) {
            return 0;
        }
        std::vector<int64_t> v(latencies);
        std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
        const int64_t median = v[v.size() / 2];
        return std::clamp<int64_t>((median + period / 2) / period, 0, kMaxLead);
    }

    /// A new core: what the one before measured doesn't hold.
    void Reset() {
        latencies.clear();
        shown_set = false;
        for (Handed& h : handed) {
            h.set = false;
        }
    }

    /// The pictures since the last call, for the per-second line; empty when none.
    std::string TakeLine(int64_t period) {
        if (s_pictures == 0 && s_unknown == 0) {
            return {};
        }
        std::string text = "tracked pictures at their first display: " +
                           std::to_string(s_pictures) + ", refreshes from the time drawn for " +
                           Histogram(s_ages) + "; " + std::to_string(s_unknown) +
                           " with eyes not handed out; lead " +
                           std::to_string(LeadRefreshes(period)) + " refreshes";
        s_ages.fill(0);
        s_pictures = 0;
        s_unknown = 0;
        return text;
    }

    /// The whole session's ages (for the log at the end).
    std::string TotalLine() const {
        return "tracked pictures at their first display, refreshes from the time drawn for " +
               Histogram(total_ages) + "; " + std::to_string(total_unknown) +
               " with eyes not handed out";
    }

private:
    struct Handed {
        int64_t from = 0, target = 0;
        CoreFrame::EyeView eye[2];
        bool set = false;
    };
    using Ages = std::array<uint32_t, kAgeHi - kAgeLo + 1>;

    static bool SameEye(const CoreFrame::EyeView& a, const CoreFrame::EyeView& b) {
        return !std::memcmp(a.position, b.position, sizeof(a.position)) &&
               !std::memcmp(a.orientation, b.orientation, sizeof(a.orientation));
    }
    static bool SameEyes(const CoreFrame::EyeView a[2], const CoreFrame::EyeView b[2]) {
        return SameEye(a[0], b[0]) && SameEye(a[1], b[1]);
    }
    /// The newest eyes handed out that `view` is: the same, or both at the point between them
    /// with the left eye's orientation.
    const Handed* Find(const CoreFrame::EyeView view[2]) const {
        for (std::size_t i = 1; i <= handed.size(); i++) {
            const Handed& h = handed[(next + handed.size() - i) % handed.size()];
            if (!h.set) {
                continue;
            }
            if (SameEyes(view, h.eye)) {
                return &h;
            }
            float mid[3];
            for (int k = 0; k < 3; k++) {
                mid[k] = 0.5f * (h.eye[0].position[k] + h.eye[1].position[k]);
            }
            if (!std::memcmp(view[0].orientation, h.eye[0].orientation, sizeof(view[0].orientation)) &&
                !std::memcmp(view[0].position, mid, sizeof(mid)) &&
                !std::memcmp(view[1].position, mid, sizeof(mid))) {
                return &h;
            }
        }
        return nullptr;
    }
    static std::string Histogram(const Ages& a) {
        std::string out;
        for (int k = kAgeLo; k <= kAgeHi; k++) {
            const uint32_t n = a[static_cast<std::size_t>(k - kAgeLo)];
            if (!n) {
                continue;
            }
            char t[32];
            std::snprintf(t, sizeof(t), "%s%s%d: %u", out.empty() ? "" : ", ",
                          k == kAgeLo ? "<=" : k == kAgeHi ? ">=" : "", k, n);
            out += t;
        }
        return out.empty() ? "(none)" : out;
    }

    std::array<Handed, 64> handed{};
    std::size_t next = 0;
    CoreFrame::EyeView last_shown[2];
    bool shown_set = false;
    std::vector<int64_t> latencies;
    Ages s_ages{}, total_ages{};
    uint32_t s_pictures = 0, s_unknown = 0, total_unknown = 0;
};

} // namespace PSXR::VR
