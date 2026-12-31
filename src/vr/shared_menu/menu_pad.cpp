// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_pad.h"

#include <algorithm>
#include <cmath>

namespace PSXR::VR::SharedMenu {

namespace {

using Menu::Id;
using Hit = Menu::MenuLayout::Hit;
using Dir = Menu::Focus::Dir;

bool IsTab(const Hit& h) {
    return h.t.id == Id::TabButton;
}

/// Between two ranges, 0 where they overlap.
float Gap(float a0, float a1, float b0, float b1) {
    return std::max({0.0f, b0 - a1, a0 - b1});
}

} // namespace

std::vector<Hit> PadTargets(const Menu::MenuLayout& layout, const Menu::MenuModel& model,
                            const Menu::MenuView& view) {
    std::vector<Hit> out;
    for (const Hit& h : layout.hits) {
        if (h.t.id == Id::None || h.t.id == Id::Scrollbar || h.t.index == Menu::kLabelIndex ||
            h.t.index == Menu::kMenuAreaIndex || h.r.W() < 4.0f || h.r.H() < 4.0f ||
            layout.HitTest(h.r.Cx(), h.r.Cy()) != h.t) {
            continue;
        }
        if (view.open_menu != Id::None &&
            !(h.t.index >= 0 && (h.t.id == view.open_menu ||
                                 (view.open_menu == Id::AutosaveCard && h.t.id == Id::AutosaveEntry)))) {
            continue;
        }
        if (model.notice.kind != Menu::ModsDialogKind::None && h.t.id != Id::DialogConfirm &&
            h.t.id != Id::DialogCancel && h.t.id != Id::DialogExtra) {
            continue;
        }
        if (PadFind(out, h.t) < 0) {
            out.push_back(h);
        }
    }
    return out;
}

int PadFind(const std::vector<Hit>& hits, Menu::Target t) {
    const auto it = std::find_if(hits.begin(), hits.end(), [&t](const Hit& h) { return h.t == t; });
    return it == hits.end() ? -1 : static_cast<int>(it - hits.begin());
}

int PadNearest(const std::vector<Hit>& hits, float x, float y) {
    int best = -1;
    float cost = 1e9f;
    for (std::size_t i = 0; i < hits.size(); i++) {
        const Menu::Rect& r = hits[i].r;
        const float d = std::hypot(Gap(r.x0, r.x1, x, x), 2.0f * Gap(r.y0, r.y1, y, y)) +
                        0.01f * std::hypot(r.Cx() - x, r.Cy() - y) + (IsTab(hits[i]) ? 1e6f : 0.0f);
        if (d < cost) {
            cost = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

int PadStep(const std::vector<Hit>& hits, const Hit& from, Dir dir, int tab) {
    const bool vertical = dir == Dir::Up || dir == Dir::Down;
    const Menu::Rect& f = from.r;
    int best = -1;
    float cost = 1e9f;
    for (std::size_t i = 0; i < hits.size(); i++) {
        const Menu::Rect& r = hits[i].r;
        if (hits[i].t == from.t) {
            continue;
        }
        float along = 0.0f, across = 0.0f, off = 0.0f;
        if (vertical) {
            const bool past = dir == Dir::Down ? r.y0 >= f.Cy() && r.Cy() > f.Cy()
                                               : r.y1 <= f.Cy() && r.Cy() < f.Cy();
            if (!past || IsTab(hits[i]) != IsTab(from)) {
                continue;
            }
            along = Gap(f.y0, f.y1, r.y0, r.y1);
            across = Gap(f.x0, f.x1, r.x0, r.x1);
            off = std::fabs(r.Cx() - f.Cx());
        } else {
            const bool past = dir == Dir::Right ? r.x0 >= f.Cx() && r.Cx() > f.Cx()
                                                : r.x1 <= f.Cx() && r.Cx() < f.Cx();
            if (!past || (IsTab(from) && IsTab(hits[i]))) {
                continue;
            }
            along = Gap(f.x0, f.x1, r.x0, r.x1);
            across = Gap(f.y0, f.y1, r.y0, r.y1);
            // Beside it, or the tabs (from them, the page): slantwise only to the row next to it,
            // when nothing is beside it (a button at that row's end)
            if (across > 0.0f && !IsTab(hits[i]) && !IsTab(from)) {
                if (dir == Dir::Left || across > 40.0f) {
                    continue;
                }
                off = 1e6f;
            }
            off += std::fabs(r.Cy() - f.Cy());
        }
        const float c = along + 2.0f * across + 0.1f * off;
        if (c < cost) {
            cost = c;
            best = static_cast<int>(i);
        }
    }
    if (best >= 0 && IsTab(hits[static_cast<std::size_t>(best)]) && !IsTab(from)) {
        if (const int open = PadFind(hits, {Id::TabButton, tab}); open >= 0) {
            return open;
        }
    }
    return best;
}

} // namespace PSXR::VR::SharedMenu
