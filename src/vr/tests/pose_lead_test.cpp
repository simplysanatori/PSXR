// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR imm-polish: PoseLead (pose_lead.h): first displays only, eyes found again (as sent and as a
// centre eye), the lead from the latency (not from the age), its limit and reset.

#include <cstdio>

#include "vr/pose_lead.h"

namespace {

int g_failed = 0;
const char* g_name = "";

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, g_name, #cond); \
            g_failed++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace PSXR::VR;
constexpr int64_t P = 8'333'333; // 120 Hz

void Eyes(int i, CoreFrame::EyeView out[2]) {
    for (int e = 0; e < 2; e++) {
        out[e] = {};
        out[e].position[0] = e ? 0.032f : -0.032f;
        out[e].position[2] = 0.001f * static_cast<float>(i);
        out[e].orientation[1] = 0.01f * static_cast<float>(i);
        out[e].orientation[3] = 1.0f;
    }
}

// A core whose pictures first show `latency` refreshes after the frame that handed their eyes out.
void Run(PoseLead& lead, int frames, int latency, int64_t* last_lead, int* last_age) {
    CoreFrame::EyeView sent[256][2];
    for (int f = 0; f < frames; f++) {
        const int64_t d = 1'000'000'000 + f * P;
        const int64_t l = lead.LeadRefreshes(P);
        *last_lead = l;
        Eyes(f, sent[f % 256]);
        lead.NoteHanded(d, d + l * P, sent[f % 256]);
        if (f >= latency) {
            // Each picture stays two refreshes (a 60 fps game at 120 Hz): only the first counts.
            const int shown = ((f - latency) / 2) * 2;
            int age = 99;
            if (lead.NoteShown(sent[shown % 256], d, P, &age)) {
                *last_age = age;
            }
        }
    }
}

void LeadFollowsLatency() {
    g_name = "lead";
    PoseLead lead;
    int64_t l = -1;
    int age = 99;
    Run(lead, 200, 5, &l, &age);
    CHECK(l == 5);
    CHECK(age == 0); // located for the display time it showed at
    lead.Reset();
    CHECK(lead.LeadRefreshes(P) == 0);
    Run(lead, 200, 20, &l, &age);
    CHECK(l == PoseLead::kMaxLead);
    CHECK(age == 20 - PoseLead::kMaxLead);
}

void CentreEye() {
    g_name = "centre eye";
    PoseLead lead;
    CoreFrame::EyeView e[2];
    Eyes(3, e);
    lead.NoteHanded(100, 100, e);
    CoreFrame::EyeView c[2] = {e[0], e[0]};
    for (int k = 0; k < 2; k++) {
        c[k].position[0] = 0.0f;
    }
    int age = 99;
    CHECK(lead.NoteShown(c, 100 + 2 * P, P, &age));
    CHECK(age == 2);
    CHECK(!lead.NoteShown(c, 100 + 3 * P, P)); // the same picture again
    CoreFrame::EyeView other[2];
    Eyes(4, other);
    CHECK(!lead.NoteShown(other, 100 + 4 * P, P)); // never handed out
    CHECK(lead.TakeLine(P).find("1 with eyes not handed out") != std::string::npos);
    CHECK(lead.TakeLine(P).empty());
}

} // namespace

int main() {
    LeadFollowsLatency();
    CentreEye();
    if (g_failed) {
        std::printf("pose_lead_test: %d failed\n", g_failed);
        return 1;
    }
    std::printf("pose_lead_test: all passed\n");
    return 0;
}
