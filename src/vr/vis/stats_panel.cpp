// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-FileCopyrightText: 2026 PSXR contributors

// PSXR next-visuals: Azahar VR c00087c07 src/frame_xr/vis/panels.cpp, the stats part only
// (ToneColor, DrawStats, DrawStatsWrist), unchanged.

#include "vr/vis/stats_panel.h"

#include <algorithm>
#include <cmath>

namespace PSXR::VR::Vis {

namespace Ink = FrameXr::Vis::Ink;

namespace {
uint32_t ToneColor(int tone, bool bar) {
    if (tone >= 2) {
        return 0xFFFF6E6Eu; // coral red (hot / saturated)
    }
    if (tone == 1) {
        return 0xFFFFCA64u; // amber (warm / high load)
    }
    return bar ? Ink::kAccent : Ink::kText;
}
} // namespace

void DrawStats(PanelArt& a, const std::vector<StatsRow>& rows) {
    a.Clear(0);
    const float w = static_cast<float>(a.Width()), h = static_cast<float>(a.Height());
    a.FillRRect(2, 2, w - 2, h - 2, 24.0f, Ink::kSheet);
    a.Text(28, 44, 24.0f, true, Ink::kText, "Stats");
    const float top = 60.0f;
    // AzaharVR statsorder: a thin rule and kGroupGap between two groups.
    constexpr float kGroupGap = 8.0f;
    int breaks = 0;
    for (std::size_t i = 1; i < rows.size(); i++) {
        breaks += rows[i].group != rows[i - 1].group ? 1 : 0;
    }
    const float row_h =
        std::min(28.0f, (h - top - 14.0f - kGroupGap * static_cast<float>(breaks)) /
                            std::max<float>(1.0f, rows.size()));
    float y = top;
    for (std::size_t i = 0; i < rows.size(); i++) {
        const StatsRow& r = rows[i];
        if (i > 0 && r.group != rows[i - 1].group) {
            a.Line(28, y + kGroupGap * 0.5f, w - 28, y + kGroupGap * 0.5f, 1.0f, Ink::kRule);
            y += kGroupGap;
        }
        const float base = y + row_h * 0.70f;
        const uint32_t val_col = ToneColor(r.tone, false);
        a.Text(28, base, 19.0f, false, Ink::kDim, r.label);
        if (r.gauge >= 0.0f) {
            const float gx0 = w * 0.44f;
            const float gx1 = w - 118.0f;
            const float gy0 = y + row_h * 0.40f;
            const float gy1 = gy0 + 7.0f;
            if (gx1 > gx0 + 24.0f) {
                a.FillRRect(gx0, gy0, gx1, gy1, 3.5f, 0x2CFFFFFFu);
                const float fill_w = std::clamp(r.gauge, 0.0f, 1.0f) * (gx1 - gx0);
                if (fill_w >= 4.0f) {
                    a.FillRRect(gx0, gy0, gx0 + fill_w, gy1, 3.5f, ToneColor(r.tone, true));
                }
            }
        }
        a.Text(w - 28, base, 19.0f, true, val_col, r.value, 2);
        y += row_h;
    }
}

void DrawStatsWrist(PanelArt& a, const std::vector<StatsRow>& rows) {
    a.Clear(0);
    const float w = static_cast<float>(a.Width()), h = static_cast<float>(a.Height());
    a.FillRRect(2, 2, w - 2, h - 2, 28.0f, Ink::kSheet);
    constexpr int kCols = 3;
    // AzaharVR statsorder: as many rows of tiles as the rows take (17: six), so none is lost.
    const int kRows = std::clamp(static_cast<int>((rows.size() + kCols - 1) / kCols), 3, 6);
    constexpr float kPad = 14.0f;
    const float kValue = kRows >= 5 ? 26.0f : (kRows > 3 ? 32.0f : 38.0f);
    const float kLabel = kRows >= 5 ? 15.0f : (kRows > 3 ? 17.0f : 19.0f);
    const float cw = (w - kPad * 2.0f) / kCols;
    const float rh = (h - kPad * 2.0f) / static_cast<float>(kRows);
    const std::size_t max_tiles = static_cast<std::size_t>(kCols * kRows);
    for (std::size_t i = 0; i < rows.size() && i < max_tiles; i++) {
        const float x0 = kPad + cw * static_cast<float>(i % kCols);
        const float y0 = kPad + rh * static_cast<float>(i / kCols);
        const float cx = x0 + cw * 0.5f, room = cw - 12.0f;
        // A value too wide for its tile is drawn smaller, never cut.
        float vs = kValue;
        while (vs > 14.0f && a.TextWidth(vs, true, rows[i].value) > room) {
            vs -= 1.0f;
        }
        float ls = kLabel;
        while (ls > 12.0f && a.TextWidth(ls, false, rows[i].label) > room) {
            ls -= 1.0f;
        }
        a.Text(cx, y0 + rh * 0.48f, vs, true, ToneColor(rows[i].tone, false),
               a.Fit(vs, true, rows[i].value, room), 1);
        a.Text(cx, y0 + rh * 0.48f + ls + 6.0f, ls, false, Ink::kDim,
               a.Fit(ls, false, rows[i].label, room), 1);
        if (rows[i].gauge >= 0.0f) {
            const float bx0 = x0 + 18.0f;
            const float bx1 = x0 + cw - 18.0f;
            const float by0 = y0 + rh - 10.0f;
            const float by1 = by0 + 4.0f;
            a.FillRRect(bx0, by0, bx1, by1, 2.0f, 0x28FFFFFFu);
            const float fw = std::clamp(rows[i].gauge, 0.0f, 1.0f) * (bx1 - bx0);
            if (fw >= 3.0f) {
                a.FillRRect(bx0, by0, bx0 + fw, by1, 2.0f, ToneColor(rows[i].tone, true));
            }
        }
        if (i % kCols != 0) {
            a.Line(x0, y0 + 12.0f, x0, y0 + rh - 12.0f, 1.0f, Ink::kRule);
        }
        if (i >= static_cast<std::size_t>(kCols)) {
            a.Line(x0 + 12.0f, y0, x0 + cw - 12.0f, y0, 1.0f, Ink::kRule);
        }
    }
}

} // namespace PSXR::VR::Vis
