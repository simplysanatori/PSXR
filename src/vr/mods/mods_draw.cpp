// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: Azahar VR's Mods tab (origin/steam-frame 5b2071420): src/frame_xr/menu/mods_tab.cpp
// (DrawMods), cheats_tab.cpp (DrawCheats) and mods_segments.cpp (DrawModsList, DrawOfferList,
// DrawTextures, DrawPackDownloads, DrawModsDialog, DrawRestartSnackbar, DrawActionSnackbar and
// their helpers), copied with what PSXR leaves out taken away (mods_view.h). Measures, colours and
// strings are Azahar's. The row tooltips are the PSXR menu's (the hit's tooltip), not drawn here.

#include "vr/mods/mods_draw.h"

#include <algorithm>
#include <cmath>
#include <string_view>

#include "vr/menu/md3_fonts.h"
#include "vr/menu/name_chip.h"

namespace PSXR::VR::Mods {

using namespace FrameXr::Menu;
namespace Sym = ::FrameXr::Menu::Icon;

namespace {

constexpr float kPanelW = 840.0f; // VrMenu::WIDTH, HEIGHT (Azahar's kPanelW, kPanelH)
constexpr float kPanelH = 560.0f;
constexpr float kPanelRadius = 28.0f; // PSXR's panel (vr_menu.cpp)

constexpr float kPad = 24.0f;
constexpr float kTop = 8.0f;
constexpr float kRow1 = 48.0f;
constexpr float kRow2 = 64.0f;
constexpr float kRowLink = 80.0f;
constexpr float kRowCatalog = 96.0f;
constexpr float kCatalogNameY = 22.0f, kCatalogByY = 50.0f, kCatalogWrapY = 76.0f;
constexpr float kRowCatalog1 = 80.0f;
constexpr float kCatalog1NameY = 26.0f, kCatalog1ByY = 54.0f;
constexpr float kLinkNameDy = -5.0f;
constexpr float kLinkLineDy = 3.0f;
constexpr float kDividerH = 17.0f;
constexpr float kBarH = 48.0f;
constexpr float kBarSide = 16.0f; ///< cheats_tab.cpp: the top bar's sides
constexpr float kStatusH = 24.0f; ///< cheats_tab.cpp: the status line under the bar
constexpr float kItemH = 48.0f;   ///< cheats_tab.cpp: a cheat's row
constexpr float kButtonH = 40.0f;
constexpr float kSwitchW = 52.0f;
constexpr float kLeading = 40.0f;
constexpr float kTrailGap = 16.0f;
constexpr float kNameGap = 24.0f;
constexpr float kSmall = 14.0f;
constexpr float kSnackH = 48.0f;
constexpr float kSnackGap = 16.0f;
constexpr float kPi = 3.14159265f;
constexpr uint32_t kInversePrimary = 0x35618E;
constexpr const char* kRestartText = "Restart the Game to Apply";

/// The kit, or only its measures: Azahar's TabMenu draws and lays out in one pass; here a pass
/// with `draw` off lays out only (the pointer's thread asks for the hits many times a second).
struct Pen {
    Kit& k;
    bool draw;

    void Fill(const Rect& r, float radius, uint32_t rgb, float op = 1.0f) {
        if (draw)
            k.Fill(r, radius, rgb, op);
    }
    void Stroke(const Rect& r, float radius, float w, uint32_t rgb, float op = 1.0f) {
        if (draw)
            k.Stroke(r, radius, w, rgb, op);
    }
    void Line(float x0, float y0, float x1, float y1, float w, uint32_t rgb) {
        if (draw)
            k.Line(x0, y0, x1, y1, w, rgb);
    }
    void Dot(float cx, float cy, float r, uint32_t rgb, float op = 1.0f) {
        if (draw)
            k.Dot(cx, cy, r, rgb, op);
    }
    float TextMid(float x, float cy, Type type, uint32_t rgb, const std::string& s, int align = 0,
                  float op = 1.0f) {
        return draw ? k.TextMid(x, cy, type, rgb, s, align, op) : k.TextWidth(type, s);
    }
    float TextSized(float x, float base, float size, bool medium, uint32_t rgb,
                    const std::string& s, int align = 0, float op = 1.0f) {
        return draw ? k.TextSized(x, base, size, medium, rgb, s, align, op)
                    : k.TextWidthSized(size, medium, s);
    }
    void Icon(float cx, float cy, float size, char32_t icon, bool filled, uint32_t rgb,
              float op = 1.0f) {
        if (draw)
            k.Icon(cx, cy, size, icon, filled, rgb, op);
    }
    void StateLayer(const Rect& r, float radius, uint32_t rgb, State st) {
        if (draw)
            k.StateLayer(r, radius, rgb, st);
    }
    void Button(const Rect& r, ButtonStyle style, char32_t icon, const std::string& label,
                State st) {
        if (draw)
            k.Button(r, style, icon, label, st);
    }
    void Switch(const Rect& r, bool on, State st) {
        if (draw)
            k.Switch(r, on, st);
    }
    void Segmented(const Rect& r, const std::vector<std::string>& o, int sel, int hover,
                   int pressed) {
        if (draw)
            k.Segmented(r, o, sel, hover, pressed);
    }
    void Clip(const Rect& r) {
        if (draw)
            k.Clip(r);
    }
    void ClearClip() {
        if (draw)
            k.ClearClip();
    }
    void Name(float x, float right, float cy, const std::string& name, NameChip chip, float op) {
        if (draw)
            NameWithChip(k, x, right, cy, name, chip, op);
    }
    float TextWidth(Type type, const std::string& s) const { return k.TextWidth(type, s); }
    float TextWidthSized(float size, bool medium, const std::string& s) const {
        return k.TextWidthSized(size, medium, s);
    }
    float CapHeightSized(float size, bool medium) const { return k.CapHeightSized(size, medium); }
    std::string Fit(Type type, const std::string& s, float w) const { return k.Fit(type, s, w); }
    float SegmentedWidth(const std::vector<std::string>& o) const { return k.SegmentedWidth(o); }
    std::vector<float> SegmentEdges(const Rect& r, const std::vector<std::string>& o) const {
        return k.SegmentEdges(r, o);
    }
};

struct ListScroll {
    std::vector<float> tops;
    float content_h = 0.0f;
    float max_scroll = 0.0f;
    float scroll = 0.0f;
    float step = kRow1;
};

ListScroll Scroll(const std::vector<float>& heights, float list_h, float want) {
    ListScroll s;
    for (const float h : heights) {
        s.tops.push_back(s.content_h);
        s.content_h += h;
    }
    const float raw_max = std::max(0.0f, s.content_h - list_h);
    if (raw_max > 0.0f) {
        s.max_scroll = s.content_h;
        for (const float t : s.tops) {
            if (t >= raw_max) {
                s.max_scroll = t;
                break;
            }
        }
    }
    s.scroll = std::clamp(want, 0.0f, s.max_scroll);
    for (std::size_t i = 0; i < s.tops.size(); i++) {
        if (s.tops[i] <= s.scroll + 0.01f) {
            s.step = heights[i];
        }
    }
    return s;
}

void Arc(Pen& kit, float cx, float cy, float r, float a0, float a1, float width, uint32_t rgb) {
    if (a1 <= a0 || !kit.draw) {
        return;
    }
    const int n = std::max(1, static_cast<int>(std::ceil((a1 - a0) / (kPi / 30.0f))));
    float px = cx + r * std::sin(a0), py = cy - r * std::cos(a0);
    for (int i = 1; i <= n; i++) {
        const float a = a0 + (a1 - a0) * static_cast<float>(i) / static_cast<float>(n);
        const float x = cx + r * std::sin(a), y = cy - r * std::cos(a);
        kit.Line(px, py, x, y, width, rgb);
        px = x;
        py = y;
    }
}

void Ring(Pen& kit, float cx, float cy, float d, int spin) {
    const float stroke = d >= 40.0f ? 4.0f : 3.0f, r = d * 0.5f - stroke * 0.5f;
    const float gap = (stroke + 4.0f) / r;
    const float t = static_cast<float>(spin) / 15.0f;
    const float start = std::fmod(t * 1.6f * kPi, 2.0f * kPi);
    const float len = kPi * (0.35f + 0.55f * (0.5f - 0.5f * std::cos(t * 2.0f * kPi / 1.5f)));
    Arc(kit, cx, cy, r, start, start + len, stroke, Tok::kPrimary);
    Arc(kit, cx, cy, r, start + len + gap, start + 2.0f * kPi - gap, stroke,
        Tok::kSecondaryContainer);
}

void RingValue(Pen& kit, float cx, float cy, float d, float frac) {
    const float stroke = d >= 40.0f ? 4.0f : 3.0f, r = d * 0.5f - stroke * 0.5f;
    const float gap = (stroke + 4.0f) / r;
    const float len = 2.0f * kPi * std::clamp(frac, 0.0f, 1.0f);
    Arc(kit, cx, cy, r, 0.0f, len, stroke, Tok::kPrimary);
    Arc(kit, cx, cy, r, len + (len > 0.0f ? gap : 0.0f), 2.0f * kPi - (len > 0.0f ? gap : 0.0f),
        stroke, Tok::kSecondaryContainer);
}

/// cheats_tab.cpp: Material 3 indeterminate linear progress.
void ProgressBar(Pen& kit, float x0, float x1, float cy, int spin) {
    const float h = 4.0f, gap = 4.0f, w = x1 - x0;
    const float t = std::fmod(static_cast<float>(spin) / 15.0f / 1.8f, 1.0f);
    const float a0 = x0 + w * std::clamp(t * 1.4f - 0.4f, 0.0f, 1.0f);
    const float a1 = x0 + w * std::clamp(t * 1.4f, 0.0f, 1.0f);
    const auto track = [&](float s0, float s1) {
        if (s1 - s0 > h) {
            kit.Fill({s0, cy - h * 0.5f, s1, cy + h * 0.5f}, h * 0.5f, Tok::kSecondaryContainer);
        }
    };
    track(x0, a0 - gap);
    if (a1 - a0 > h) {
        kit.Fill({a0, cy - h * 0.5f, a1, cy + h * 0.5f}, h * 0.5f, Tok::kPrimary);
    }
    track(a1 + gap, x1);
}

/// mods_segments.cpp: Material 3 checkbox (value 0 off, 1 some, 2 on).
void Checkbox(Pen& kit, float cx, float cy, int value, bool enabled) {
    const Rect b{cx - 9.0f, cy - 9.0f, cx + 9.0f, cy + 9.0f};
    const float op = enabled ? 1.0f : kDisabledContent;
    if (value == 0) {
        kit.Stroke(b, 2.0f, 2.0f, enabled ? Tok::kOnSurfaceVariant : Tok::kOnSurface, op);
        return;
    }
    kit.Fill(b, 2.0f, enabled ? Tok::kPrimary : Tok::kOnSurface, op);
    const uint32_t mark = enabled ? Tok::kOnPrimary : Tok::kSurface;
    if (value == 1) {
        kit.Line(cx - 5.0f, cy, cx + 5.0f, cy, 2.0f, mark);
    } else {
        kit.Line(cx - 5.0f, cy + 0.5f, cx - 1.5f, cy + 4.0f, 2.0f, mark);
        kit.Line(cx - 1.5f, cy + 4.0f, cx + 5.5f, cy - 3.5f, 2.0f, mark);
    }
}

float ButtonWidth(const Pen& kit, const std::string& label, bool icon, float side = 24.0f) {
    return kit.TextWidth(Type::Label, label) + (icon ? 28.0f : 0.0f) + side * 2.0f;
}

void RowText(Pen& kit, float x, float right, float cy, const std::string& name, NameChip chip,
             const std::string& detail, bool detail_error, float op, bool two_line = false) {
    const float ny = detail.empty() && !two_line ? cy : cy - 11.0f;
    kit.Name(x, right, ny, name, chip, op);
    if (!detail.empty()) {
        kit.TextSized(x, cy + 13.0f + kit.CapHeightSized(kSmall, false) * 0.5f, kSmall, false,
                      detail_error ? Tok::kError : Tok::kOnSurfaceVariant,
                      kit.Fit(Type::Tooltip, detail, right - x), 0, op);
    }
}

struct BylineFit {
    bool created_by = true;
    std::string author;
    std::vector<std::string> parts;
    std::vector<std::size_t> index;
    std::size_t first = 0;
    bool Wraps() const { return first < parts.size(); }
};

BylineFit FitByline(const Pen& kit, float width, const std::string& author, bool created_by,
                    const std::vector<std::string>& parts) {
    BylineFit f;
    f.created_by = created_by;
    float lead_w = 0.0f;
    if (!author.empty()) {
        const float cb = created_by ? kit.TextWidthSized(kSmall, false, "Created by ") : 0.0f;
        f.author = kit.Fit(Type::Tooltip, author, std::max(24.0f, width - cb));
        lead_w = cb + kit.TextWidthSized(kSmall, false, f.author);
    }
    std::vector<float> widths;
    for (std::size_t i = 0; i < parts.size(); i++) {
        if (!parts[i].empty()) {
            f.parts.push_back(parts[i]);
            f.index.push_back(i);
            widths.push_back(kit.TextWidthSized(kSmall, false, parts[i]));
        }
    }
    f.first = BylineSplit(lead_w, widths, kit.TextWidthSized(kSmall, false, " · "), width);
    return f;
}

/// Azahar's DrawByline. PSXR: the author is not a link (no browser to open from the headset yet).
void DrawByline(Pen& kit, float x, float right, float y1, float y2, const BylineFit& f,
                std::size_t error_part, float op) {
    const float cap = kit.CapHeightSized(kSmall, false) * 0.5f;
    float base = y1 + cap;
    float at = x;
    if (!f.author.empty()) {
        if (f.created_by) {
            at += kit.TextSized(at, base, kSmall, false, Tok::kOnSurfaceVariant, "Created by ", 0,
                                op);
        }
        at += kit.TextSized(at, base, kSmall, false, Tok::kOnSurfaceVariant, f.author, 0, op);
    }
    for (std::size_t i = 0; i < f.parts.size(); i++) {
        if (i == f.first) {
            base = y2 + cap;
            at = x;
        }
        const std::string text = (at > x ? " · " : "") + f.parts[i];
        if (right - at < 24.0f) {
            continue;
        }
        at += kit.TextSized(at, base, kSmall, false,
                            f.index[i] == error_part ? Tok::kError : Tok::kOnSurfaceVariant,
                            kit.Fit(Type::Tooltip, text, right - at), 0, op);
    }
}

float CatalogRowH(const Pen& kit, float width, const std::string& author,
                  const std::vector<std::string>& parts) {
    return FitByline(kit, width, author, true, parts).Wraps() ? kRowCatalog : kRowCatalog1;
}

void CatalogRowText(Pen& kit, float x, float right, const Rect& row, const std::string& name,
                    NameChip chip, const std::string& author,
                    const std::vector<std::string>& parts, std::size_t error_part) {
    const BylineFit f = FitByline(kit, right - x, author, true, parts);
    const bool wraps = f.Wraps();
    const float name_y = row.y0 + (wraps ? kCatalogNameY : kCatalog1NameY);
    const float by_y = row.y0 + (wraps ? kCatalogByY : kCatalog1ByY);
    RowText(kit, x, right, name_y, name, chip, "", false, 1.0f);
    DrawByline(kit, x, right, by_y, row.y0 + kCatalogWrapY, f, error_part, 1.0f);
}

void EmptyState(Pen& kit, const Rect& area, char32_t icon, bool ring, int spin,
                const std::string& title, const std::string& line) {
    const float icon_h = 48.0f, title_h = 24.0f, small_h = 20.0f;
    const float h = icon_h + 16.0f + title_h + (line.empty() ? 0.0f : 8.0f + small_h);
    float y = area.Cy() - h * 0.5f;
    if (ring) {
        Ring(kit, area.Cx(), y + icon_h * 0.5f, 48.0f, spin);
    } else {
        kit.Icon(area.Cx(), y + icon_h * 0.5f, icon_h, icon, false, Tok::kOnSurfaceVariant);
    }
    y += icon_h + 16.0f;
    kit.TextMid(area.Cx(), y + title_h * 0.5f, Type::Title, Tok::kOnSurface, title, 1);
    y += title_h;
    if (!line.empty()) {
        y += 8.0f;
        kit.TextSized(area.Cx(), y + 15.0f, kSmall, false, Tok::kOnSurfaceVariant,
                      kit.Fit(Type::Tooltip, line, area.W()), 1);
    }
}

std::vector<std::string> Wrap(const Pen& kit, const std::string& s, float size, bool medium,
                              float width, int max_lines) {
    std::vector<std::string> lines;
    std::size_t para = 0;
    while (para <= s.size()) {
        std::size_t para_end = s.find('\n', para);
        if (para_end == std::string::npos) {
            para_end = s.size();
        }
        const std::string p = s.substr(para, para_end - para);
        std::string line;
        std::size_t at = 0;
        while (at < p.size()) {
            std::size_t end = p.find(' ', at);
            if (end == std::string::npos) {
                end = p.size();
            }
            const std::string word = p.substr(at, end - at);
            const std::string next = line.empty() ? word : line + " " + word;
            if (!line.empty() && kit.TextWidthSized(size, medium, next) > width) {
                lines.push_back(line);
                line = word;
            } else {
                line = next;
            }
            at = end + 1;
        }
        if (!line.empty()) {
            lines.push_back(line);
        }
        para = para_end + 1;
    }
    if (static_cast<int>(lines.size()) > max_lines) {
        std::string last = lines[static_cast<std::size_t>(max_lines - 1)];
        for (std::size_t i = static_cast<std::size_t>(max_lines); i < lines.size(); i++) {
            last += " " + lines[i];
        }
        lines.resize(static_cast<std::size_t>(max_lines));
        while (last.size() > 1 && kit.TextWidthSized(size, medium, last + "…") > width) {
            last.pop_back();
        }
        lines.back() = last + "…";
    }
    return lines;
}

/// The row's tooltip: why it may not fit, then its notes (Azahar's RowTip, without the versions).
std::string RowTip(const std::string& notes) {
    return notes;
}

float OfferTextRight(const Pen& kit, const ModOffer& o, float x1) {
    float right = x1;
    switch (o.state) {
    case OfferState::Install:
    case OfferState::Unavailable:
        right = x1 - ButtonWidth(kit, OfferButtonLabel(o), false, 24.0f);
        break;
    case OfferState::Installing:
        right = x1 - ButtonWidth(kit, LabelFor(Id::PackCancel), false, 12.0f) - 32.0f;
        break;
    case OfferState::Installed:
        right = x1 - ButtonWidth(kit, "Installed", true, 12.0f) + 24.0f;
        break;
    }
    return right - kNameGap;
}

float PackTextRight(const Pen& kit, const PackOffer& o, float x1) {
    float right = x1;
    switch (o.state) {
    case PackOfferState::Download:
    case PackOfferState::Update:
    case PackOfferState::Failed:
    case PackOfferState::Unavailable:
        right = x1 - ButtonWidth(kit, PackButtonLabel(o), false, 24.0f);
        break;
    case PackOfferState::Downloading: {
        float x = x1 - ButtonWidth(kit, LabelFor(Id::PackCancel), false, 12.0f) - 4.0f;
        if (o.percent >= 0) {
            x -= kit.TextWidth(Type::Label, "100%") + 12.0f;
        }
        right = x - 24.0f;
        break;
    }
    case PackOfferState::Installed:
        right = x1 - ButtonWidth(kit, "Installed", true, 12.0f) + 24.0f;
        break;
    }
    return right - kNameGap;
}

/// The pass: Azahar's TabMenu members (layout, AddHit, StateOf) for the Mods tab alone.
class Painter {
public:
    Painter(Kit& k, const ModsView& v, const Pointing& p, bool draw)
        : kit{k, draw}, model(v.model), view(v.view), pointing(p) {}

    Layout layout;

    void DrawMods(const Rect& pane);

private:
    Pen kit;
    const ModsModel& model;
    const ModsViewState& view;
    const Pointing& pointing;

    State StateOf(Target t, bool enabled = true) const {
        if (!enabled) {
            return State::Disabled;
        }
        if (pointing.pressed == t) {
            return State::Pressed;
        }
        if (pointing.hover == t) {
            return State::Hover;
        }
        return State::Rest;
    }
    void AddHit(const Rect& r, Target t, const Rect& clip, std::string tooltip = {}) {
        const Rect c{std::max(r.x0, clip.x0), std::max(r.y0, clip.y0), std::min(r.x1, clip.x1),
                     std::min(r.y1, clip.y1)};
        if (c.x1 > c.x0 && c.y1 > c.y0) {
            layout.hits.push_back({c, t, std::move(tooltip), false});
        }
    }
    float ScrollWanted() const { return view.scroll; }

    void DrawCheats(const Rect& area);
    void DrawModsList(const Rect& area);
    void DrawOfferList(const Rect& area, const Rect& c, const Rect& list);
    void DrawTextures(const Rect& area);
    void DrawPackDownloads(const Rect& area, float bottom);
    void DrawModsDialog(const ModsDialog& d);
    float DrawRestartSnackbar(const Rect& area, const std::string& text);
    float DrawActionSnackbar(const Rect& area, const std::string& text, Id action_id,
                             float bottom);
    void DrawScrollbar(const Rect& list, float right, float content_h, float max_scroll,
                       float scroll);
    ModsDialog DialogFor() const;
};

void Painter::DrawScrollbar(const Rect& list, float right, float content_h, float max_scroll,
                            float scroll) {
    const Scrolling::Bar bar{list, right, content_h, max_scroll};
    if (!bar.Valid()) {
        return;
    }
    layout.bar = bar;
    const bool held = pointing.pressed.id == Id::Scrollbar;
    const bool wide = held || pointing.hover.id == Id::Scrollbar;
    if (wide) {
        kit.Fill(Scrolling::TrackRect(bar, true), Scrolling::kBarHoverW * 0.5f, Tok::kOnSurface,
                 0.08f);
    }
    const Rect thumb = Scrolling::ThumbRect(bar, scroll, wide);
    kit.Fill(thumb, thumb.W() * 0.5f, held ? Tok::kPrimary : Tok::kOnSurfaceVariant,
             held ? 1.0f : wide ? 0.72f : 0.38f);
    const Rect everything{0.0f, 0.0f, kPanelW, kPanelH};
    AddHit(Scrolling::HitRect(bar), {Id::Scrollbar}, everything);
}

ModsDialog Painter::DialogFor() const {
    if (model.dialog.kind != ModsDialogKind::None) {
        return model.dialog;
    }
    // Azahar's CompatConfirmDialog for a cheat made for another version.
    if (view.confirm_cheat >= 0 &&
        view.confirm_cheat < static_cast<int>(model.cheats.cheats.size())) {
        const CheatItem& o = model.cheats.cheats[static_cast<std::size_t>(view.confirm_cheat)];
        if (o.name == view.confirm_key && !o.version_note.empty()) {
            return {ModsDialogKind::Mismatch, CheatMismatchBody(o.version_note), "Turn On Anyway"};
        }
    }
    return {};
}

void Painter::DrawMods(const Rect& pane) {
    constexpr float kSegH = 48.0f, kGap = 12.0f;
    const Rect c{pane.x0 + kPad, pane.y0 + kPad, pane.x1 - kPad, pane.y1 - kPad};
    if (!model.has_game) {
        // PSXR: the menu opens with no game too (the Games tab); Azahar's always has one.
        EmptyState(kit, c, Sym::kExtension, false, 0, "No Game Running", "");
        return;
    }
    const std::vector<std::string>& opts = SegmentLabels();
    const Rect seg{c.x0, c.y0, c.x0 + kit.SegmentedWidth(opts), c.y0 + kSegH};
    const int hover = pointing.hover.id == Id::ModsSegment ? pointing.hover.index : -1;
    const int pressed = pointing.pressed.id == Id::ModsSegment ? pointing.pressed.index : -1;
    const ModsSegment segment = ShownSegment(model, view.segment);
    kit.Segmented(seg, opts, static_cast<int>(segment), hover, pressed);
    const auto e = kit.SegmentEdges(seg, opts);
    for (int i = 0; i < static_cast<int>(opts.size()); i++) {
        AddHit({e[static_cast<std::size_t>(i)], seg.y0, e[static_cast<std::size_t>(i + 1)], seg.y1},
               {Id::ModsSegment, i}, pane);
    }
    const Rect area{pane.x0, seg.y1 + kGap, pane.x1, pane.y1};
    switch (segment) {
    case ModsSegment::Cheats:
        DrawCheats(area);
        break;
    case ModsSegment::Mods:
        DrawModsList(area);
        break;
    case ModsSegment::Textures:
        DrawTextures(area);
        break;
    }
}

// ---- Cheats (cheats_tab.cpp DrawCheats) ----

void Painter::DrawCheats(const Rect& area) {
    const CheatsModel& m = model.cheats;
    const Rect c{area.x0 + kPad, area.y0, area.x1 - kPad, area.y1 - kPad};
    const bool downloading = m.download == DownloadState::Downloading;
    const bool failed = m.download == DownloadState::Failed;
    const bool can_download = m.can_download;
    // PSXR: no cheat files, Add Cheat or emulator cheat window yet (Azahar's top bar's right end).
    if (m.cheats.empty()) {
        const Rect mid{c.x0, c.y0 + kBarH, c.x1, c.y1};
        const float icon = 48.0f, title_h = 24.0f, small_h = 20.0f, button_h = 48.0f;
        const bool none_found = m.download == DownloadState::Done;
        const bool with_status = failed && !m.status.empty();
        const bool with_button = !downloading && can_download;
        const float h = icon + 16.0f + title_h + (with_status ? 8.0f + small_h : 0.0f) +
                        (with_button ? 24.0f + button_h : 0.0f);
        float y = mid.Cy() - h * 0.5f;
        if (downloading) {
            Ring(kit, mid.Cx(), y + icon * 0.5f, 48.0f, m.spin);
        } else {
            kit.Icon(mid.Cx(), y + icon * 0.5f, icon, failed ? Sym::kCloudOff : Sym::kCode, false,
                     failed ? Tok::kError : Tok::kOnSurfaceVariant);
        }
        y += icon + 16.0f;
        const char* title = downloading  ? "Downloading Cheats"
                            : failed     ? "Download Failed"
                            : none_found ? "No Cheats for This Game"
                                         : "No Cheats";
        kit.TextMid(mid.Cx(), y + title_h * 0.5f, Type::Title, Tok::kOnSurface, title, 1);
        y += title_h;
        if (with_status) {
            y += 8.0f;
            kit.TextSized(mid.Cx(), y + 15.0f, kSmall, false, Tok::kOnSurfaceVariant,
                          kit.Fit(Type::Tooltip, FailureReason(m.status), mid.W()), 1);
            y += small_h;
        }
        if (with_button) {
            y += 24.0f;
            const std::string label = failed ? "Try Again" : LabelFor(Id::DownloadCheats);
            const float w = ButtonWidth(kit, label, true);
            const Rect b{mid.Cx() - w * 0.5f, y, mid.Cx() + w * 0.5f, y + button_h};
            kit.Button(b, ButtonStyle::Filled, failed ? Sym::kRefresh : Sym::kCloudDownload, label,
                       StateOf({Id::DownloadCheats}));
            AddHit(b, {Id::DownloadCheats}, area);
        }
        layout.max_scroll = 0.0f;
        return;
    }
    if (can_download) {
        const std::string label = LabelFor(Id::DownloadCheats);
        const Rect dl{c.x0, c.y0, c.x0 + ButtonWidth(kit, label, true, kBarSide), c.y0 + kBarH};
        kit.Button(dl, ButtonStyle::Tonal, Sym::kCloudDownload, label,
                   StateOf({Id::DownloadCheats}, !downloading));
        if (!downloading) {
            AddHit(dl, {Id::DownloadCheats}, area);
        }
    }
    float top = c.y0 + kBarH + 8.0f;
    if (downloading || !m.status.empty()) {
        const float cy = top + kStatusH * 0.5f;
        if (downloading) {
            ProgressBar(kit, c.x0, c.x1, cy, m.spin);
        } else {
            const std::string text =
                failed ? "Download Failed: " + FailureReason(m.status) : m.status;
            kit.TextSized(c.x0, cy + kit.CapHeightSized(kSmall, false) * 0.5f, kSmall, false,
                          failed ? Tok::kError : Tok::kOnSurfaceVariant,
                          kit.Fit(Type::Tooltip, text, c.W()));
        }
        top += kStatusH + 4.0f;
    }

    const Rect list{area.x0, top, area.x1, area.y1 - 8.0f};
    const std::vector<CheatRow> rows =
        CheatRows(m, view.cheats_other_open, view.cheats_toggled_groups);
    const float content_h = kItemH * static_cast<float>(rows.size());
    const float max_scroll = std::max(0.0f, std::ceil((content_h - list.H()) / kItemH) * kItemH);
    layout.max_scroll = max_scroll;
    layout.scroll_step = kItemH;
    const float scroll = std::clamp(view.scroll, 0.0f, max_scroll);
    kit.Clip(list);
    for (std::size_t n = 0; n < rows.size(); n++) {
        const float y = list.y0 - scroll + kItemH * static_cast<float>(n);
        if (y + kItemH <= list.y0 || y >= list.y1) {
            continue;
        }
        const Rect row{c.x0 - 12.0f, y, c.x1 + 12.0f, y + kItemH};
        const float cy = row.Cy();
        if (rows[n].kind == CheatRow::Kind::Note) {
            kit.TextSized(c.x0, cy + kit.CapHeightSized(kSmall, false) * 0.5f, kSmall, false,
                          Tok::kOnSurfaceVariant, kAllOtherVersionNote);
            continue;
        }
        if (rows[n].kind == CheatRow::Kind::GroupHeader) { // RC3: a category of the cht file
            if (n > 0) {
                kit.Line(c.x0, y, c.x1, y, 1.0f, Tok::kOutlineVariant);
            }
            const Target t{Id::CheatGroup, rows[n].index};
            kit.StateLayer(row, 12.0f, Tok::kOnSurface, StateOf(t));
            AddHit(row, t, list);
            kit.TextMid(
                c.x0, cy, Type::Label, Tok::kPrimary,
                kit.Fit(Type::Label, CategoryHeader(rows[n].label, rows[n].count, rows[n].on),
                        c.W() - 48.0f));
            const float vx = c.x1 - kSwitchW * 0.5f, d = rows[n].open ? -1.0f : 1.0f;
            kit.Line(vx - 6.0f, cy - 3.0f * d, vx, cy + 3.0f * d, 2.0f, Tok::kOnSurfaceVariant);
            kit.Line(vx, cy + 3.0f * d, vx + 6.0f, cy - 3.0f * d, 2.0f, Tok::kOnSurfaceVariant);
            continue;
        }
        if (rows[n].kind == CheatRow::Kind::Header) {
            int count = 0, on = 0;
            for (const CheatItem& ch : m.cheats) {
                if (CheatForOtherVersion(ch)) {
                    count++;
                    on += ch.enabled ? 1 : 0;
                }
            }
            if (n > 0 && (rows[n - 1].kind == CheatRow::Kind::Cheat ||
                          rows[n - 1].kind == CheatRow::Kind::GroupHeader)) {
                kit.Line(c.x0, y, c.x1, y, 1.0f, Tok::kOutlineVariant);
            }
            const Target t{Id::CheatsOtherVersion};
            kit.StateLayer(row, 12.0f, Tok::kOnSurface, StateOf(t));
            AddHit(row, t, list);
            kit.TextMid(c.x0, cy, Type::Label, Tok::kPrimary,
                        kit.Fit(Type::Label, OtherVersionHeader(count, on), c.W() - 48.0f));
            const float vx = c.x1 - kSwitchW * 0.5f, d = view.cheats_other_open ? -1.0f : 1.0f;
            kit.Line(vx - 6.0f, cy - 3.0f * d, vx, cy + 3.0f * d, 2.0f, Tok::kOnSurfaceVariant);
            kit.Line(vx, cy + 3.0f * d, vx + 6.0f, cy - 3.0f * d, 2.0f, Tok::kOnSurfaceVariant);
            continue;
        }
        const int i = rows[n].index;
        const CheatItem& cheat = m.cheats[static_cast<std::size_t>(i)];
        const Target t{Id::Cheat, i};
        const State st = StateOf(t);
        kit.StateLayer(row, 12.0f, Tok::kOnSurface, st);
        AddHit(row, t, list);
        kit.Switch({c.x1 - kSwitchW, row.y0, c.x1, row.y1}, cheat.enabled, st);
        float right = c.x1 - kSwitchW - kNameGap;
        const std::string version = VersionChip(cheat.version_note);
        if (!version.empty()) {
            constexpr float kChipH = 32.0f, kChipPad = 12.0f;
            const float cw = kit.TextWidth(Type::Label, version) + kChipPad * 2.0f;
            const Rect chip{c.x1 - kSwitchW - kTrailGap - cw, cy - kChipH * 0.5f,
                            c.x1 - kSwitchW - kTrailGap, cy + kChipH * 0.5f};
            kit.Stroke(chip, 8.0f, 1.0f, Tok::kError);
            kit.TextMid(chip.Cx(), cy, Type::Label, Tok::kError, version, 1);
            right = chip.x0 - kNameGap;
        }
        // Azahar: the developer's own have the Verified chip; PSXR: a catalogue cheat marked
        // verified (tested here) has it.
        const float left_x = rows[n].indented ? c.x0 + 16.0f : c.x0; // RC3
        kit.Name(left_x, right, cy, cheat.name, ChipFor(cheat.verified), 1.0f);
    }
    kit.ClearClip();
    DrawScrollbar(list, area.x1, content_h, max_scroll, scroll);
    DrawModsDialog(DialogFor());
}

// ---- Mods (mods_segments.cpp DrawModsList, DrawOfferList) ----

void Painter::DrawOfferList(const Rect& area, const Rect& c, const Rect& list) {
    const ModsListModel& m = model.mods;
    std::vector<float> heights;
    for (const ModOffer& o : m.available) {
        heights.push_back(CatalogRowH(kit, OfferTextRight(kit, o, c.x1) - c.x0, o.author,
                                      OfferParts(o)));
    }
    const ListScroll s = Scroll(heights, list.H(), ScrollWanted());
    layout.max_scroll = s.max_scroll;
    layout.scroll_step = s.step;
    kit.Clip(list);
    for (std::size_t i = 0; i < m.available.size(); i++) {
        const float y = list.y0 + s.tops[i] - s.scroll;
        const float rh = heights[i];
        if (y + rh <= list.y0 || y >= list.y1) {
            continue;
        }
        const int idx = static_cast<int>(i);
        const ModOffer& o = m.available[i];
        const Rect row{c.x0 - 12.0f, y, c.x1 + 12.0f, y + rh};
        const float cy = row.Cy();
        float right = c.x1;
        switch (o.state) {
        case OfferState::Install:
        case OfferState::Unavailable: {
            const std::string label = OfferButtonLabel(o);
            const float w = ButtonWidth(kit, label, false, 24.0f);
            const Rect b{c.x1 - w, cy - kButtonH * 0.5f, c.x1, cy + kButtonH * 0.5f};
            const bool on = o.state == OfferState::Install && !m.busy;
            kit.Button(b, ButtonStyle::Tonal, 0, label, StateOf({Id::ModInstall, idx}, on));
            if (on) {
                AddHit({b.x0, cy - 24.0f, b.x1, cy + 24.0f}, {Id::ModInstall, idx}, list);
            }
            right = b.x0;
            break;
        }
        case OfferState::Installing: {
            const std::string label = LabelFor(Id::PackCancel);
            const float w = ButtonWidth(kit, label, false, 12.0f);
            const Rect b{c.x1 - w, cy - kButtonH * 0.5f, c.x1, cy + kButtonH * 0.5f};
            kit.Button(b, ButtonStyle::Text, 0, label, State::Disabled);
            Ring(kit, b.x0 - 16.0f, cy, 24.0f, m.spin);
            right = b.x0 - 32.0f;
            break;
        }
        case OfferState::Installed: {
            const std::string label = "Installed";
            const float w = ButtonWidth(kit, label, true, 12.0f);
            const Rect b{c.x1 - w + 12.0f, cy - kButtonH * 0.5f, c.x1 + 12.0f,
                         cy + kButtonH * 0.5f};
            kit.Button(b, ButtonStyle::Text, Sym::kCheck, label, State::Disabled);
            right = b.x0 + 12.0f;
            break;
        }
        }
        const float name_right = right - kNameGap;
        AddHit({row.x0, y, name_right, y + rh}, {Id::ModNote, idx}, list, RowTip(o.notes));
        CatalogRowText(kit, c.x0, name_right, row, o.name, ChipFor(o.verified, o.recommended),
                       o.author, OfferParts(o), !o.note.empty() && o.error ? 1 : std::string::npos);
    }
    kit.ClearClip();
    DrawScrollbar(list, area.x1, s.content_h, s.max_scroll, s.scroll);
}

void Painter::DrawModsList(const Rect& area) {
    const ModsListModel& m = model.mods;
    const Rect c{area.x0 + kPad, area.y0 + kTop, area.x1 - kPad, area.y1 - kPad};
    layout.max_scroll = 0.0f;
    float bottom = area.y1 - 8.0f;
    if (m.needs_restart) {
        bottom = DrawRestartSnackbar(area, m.notice);
    }
    if (view.mods_page == ModsPage::Install) {
        const Rect back{c.x0 - 12.0f, c.y0, c.x0 + 36.0f, c.y0 + kBarH};
        kit.StateLayer(back, 24.0f, Tok::kOnSurfaceVariant, StateOf({Id::ModsBack}));
        kit.Icon(back.Cx(), back.Cy(), 24.0f, Sym::kArrowBack, false, Tok::kOnSurface);
        AddHit(back, {Id::ModsBack}, area);
        kit.TextMid(back.x1 + 12.0f, back.Cy(), Type::Title, Tok::kOnSurface,
                    LabelFor(Id::InstallMods));
        const float top = c.y0 + kBarH + 8.0f;
        const Rect list{area.x0, top, area.x1, bottom};
        if (m.catalog == CatalogState::Failed) {
            const Rect area_e{c.x0, top, c.x1, bottom};
            const Rect text_e{area_e.x0, area_e.y0, area_e.x1, area_e.y1 - 64.0f};
            EmptyState(kit, text_e, Sym::kInfo, false, 0, "Couldn't Load Mods",
                       "Check the connection, then try again");
            const Rect rb{text_e.Cx() - 60.0f, text_e.Cy() + 82.0f, text_e.Cx() + 60.0f,
                          text_e.Cy() + 122.0f};
            kit.Button(rb, ButtonStyle::Tonal, 0, "Retry", StateOf({Id::InstallMods}));
            AddHit(rb, {Id::InstallMods}, area);
        } else if (m.catalog != CatalogState::Ready) {
            EmptyState(kit, {c.x0, top, c.x1, bottom}, 0, true, m.spin, "Loading Mods", "");
        } else if (m.available.empty()) {
            EmptyState(kit, {c.x0, top, c.x1, bottom}, Sym::kExtension, false, 0,
                       "No Mods for This Game", "");
        } else {
            DrawOfferList(area, c, list);
        }
        DrawModsDialog(DialogFor());
        return;
    }

    const std::string install = LabelFor(Id::InstallMods);
    if (m.loaded.empty()) {
        const Rect a{c.x0, c.y0, c.x1, bottom};
        const float h = 48.0f + 16.0f + 24.0f + 24.0f + kBarH;
        float y = a.Cy() - h * 0.5f;
        kit.Icon(a.Cx(), y + 24.0f, 48.0f, Sym::kExtension, false, Tok::kOnSurfaceVariant);
        y += 48.0f + 16.0f;
        kit.TextMid(a.Cx(), y + 12.0f, Type::Title, Tok::kOnSurface, "No Mods", 1);
        y += 24.0f + 24.0f;
        const float w = ButtonWidth(kit, install, true, 24.0f);
        const Rect b{a.Cx() - w * 0.5f, y, a.Cx() + w * 0.5f, y + kBarH};
        kit.Button(b, ButtonStyle::Filled, Sym::kDownload, install, StateOf({Id::InstallMods}));
        AddHit(b, {Id::InstallMods}, area);
        DrawModsDialog(DialogFor());
        return;
    }
    {
        const Rect b{c.x0, c.y0, c.x0 + ButtonWidth(kit, install, true, 24.0f), c.y0 + kBarH};
        kit.Button(b, ButtonStyle::Tonal, Sym::kDownload, install, StateOf({Id::InstallMods}));
        AddHit(b, {Id::InstallMods}, area);
    }
    const float top = c.y0 + kBarH + 8.0f;
    const Rect list{area.x0, top, area.x1, bottom};
    const std::string remove = LabelFor(Id::ModRemove);
    const float remove_w = ButtonWidth(kit, remove, false, 12.0f);
    const float loaded_right =
        c.x1 - kSwitchW - kTrailGap + 12.0f - remove_w + 12.0f - kNameGap;
    std::vector<float> heights;
    for (const ModRow& r : m.loaded) {
        heights.push_back(!r.author.empty()
                              ? (FitByline(kit, loaded_right - c.x0, r.author, true, {r.detail})
                                         .Wraps()
                                     ? kRowCatalog
                                     : kRowLink)
                          : r.detail.empty() ? kRow1
                                             : kRow2);
    }
    const ListScroll s = Scroll(heights, list.H(), ScrollWanted());
    layout.max_scroll = s.max_scroll;
    layout.scroll_step = s.step;
    kit.Clip(list);
    for (std::size_t i = 0; i < m.loaded.size(); i++) {
        const float ih = heights[i];
        const float y = top + s.tops[i] - s.scroll;
        if (y + ih <= list.y0 || y >= list.y1) {
            continue;
        }
        const int idx = static_cast<int>(i);
        const ModRow& r = m.loaded[i];
        const Rect row{c.x0 - 12.0f, y, c.x1 + 12.0f, y + ih};
        const float cy = row.Cy();
        const bool enabled = !m.busy;
        if (r.managed) {
            const State st = StateOf({Id::Mod, idx}, enabled);
            kit.StateLayer(row, 16.0f, Tok::kOnSurface, st);
            kit.Switch({c.x1 - kSwitchW, row.y0, c.x1, row.y1}, r.active, st);
            if (enabled) {
                AddHit(row, {Id::Mod, idx}, list, r.notes);
            }
        }
        const float rx1 = c.x1 - kSwitchW - kTrailGap + 12.0f;
        const Rect b{rx1 - remove_w, cy - kButtonH * 0.5f, rx1, cy + kButtonH * 0.5f};
        kit.Button(b, ButtonStyle::Text, 0, remove, StateOf({Id::ModRemove, idx}, enabled));
        if (enabled) {
            AddHit({b.x0, cy - 24.0f, b.x1, cy + 24.0f}, {Id::ModRemove, idx}, list);
        }
        const float op = enabled ? 1.0f : kDisabledContent;
        const float text_right = b.x0 + 12.0f - kNameGap;
        if (r.author.empty()) {
            RowText(kit, c.x0, text_right, cy, r.name, ChipFor(r.verified, r.recommended), r.detail,
                    false, op);
        } else {
            const BylineFit f = FitByline(kit, text_right - c.x0, r.author, true, {r.detail});
            const bool wraps = f.Wraps();
            const float by_y = wraps ? row.y0 + kCatalogByY : cy + kLinkLineDy + 13.0f;
            if (wraps) {
                RowText(kit, c.x0, text_right, row.y0 + kCatalogNameY, r.name,
                        ChipFor(r.verified, r.recommended), "", false, op);
            } else {
                RowText(kit, c.x0, text_right, cy + kLinkNameDy, r.name,
                        ChipFor(r.verified, r.recommended), "", false, op, true);
            }
            DrawByline(kit, c.x0, text_right, by_y, row.y0 + kCatalogWrapY, f, std::string::npos,
                       op);
        }
    }
    kit.ClearClip();
    DrawScrollbar(list, area.x1, s.content_h, s.max_scroll, s.scroll);
    DrawModsDialog(DialogFor());
}

// ---- Textures (mods_segments.cpp DrawTextures, DrawPackDownloads) ----

void Painter::DrawTextures(const Rect& area) {
    const TexturesModel& m = model.textures;
    const Rect c{area.x0 + kPad, area.y0 + kTop, area.x1 - kPad, area.y1 - kPad};
    layout.max_scroll = 0.0f;
    float bottom = area.y1 - 8.0f;
    if (m.needs_restart) {
        bottom = DrawRestartSnackbar(area, {});
    } else if (!m.update_name.empty() && view.textures_page == TexturesPage::Packs) {
        bottom = DrawActionSnackbar(area, UpdateNoteText(m.update_name), Id::UpdateNote, bottom);
    }
    if (view.textures_page == TexturesPage::Download) {
        DrawPackDownloads(area, bottom);
        DrawModsDialog(DialogFor());
        return;
    }
    const std::string download = LabelFor(Id::DownloadPacks);
    if (m.packs.empty()) {
        const Rect a{c.x0, c.y0, c.x1, bottom};
        const float h = 48.0f + 16.0f + 24.0f + 24.0f + kBarH;
        float y = a.Cy() - h * 0.5f;
        kit.Icon(a.Cx(), y + 24.0f, 48.0f, Sym::kTexture, false, Tok::kOnSurfaceVariant);
        y += 48.0f + 16.0f;
        kit.TextMid(a.Cx(), y + 12.0f, Type::Title, Tok::kOnSurface, "No Texture Packs", 1);
        y += 24.0f + 24.0f;
        const float w = ButtonWidth(kit, download, true, 24.0f);
        const Rect b{a.Cx() - w * 0.5f, y, a.Cx() + w * 0.5f, y + kBarH};
        kit.Button(b, ButtonStyle::Filled, Sym::kDownload, download, StateOf({Id::DownloadPacks}));
        AddHit(b, {Id::DownloadPacks}, area);
        DrawModsDialog(DialogFor());
        return;
    }
    {
        const Rect b{c.x0, c.y0, c.x0 + ButtonWidth(kit, download, true, 24.0f), c.y0 + kBarH};
        kit.Button(b, ButtonStyle::Tonal, Sym::kDownload, download, StateOf({Id::DownloadPacks}));
        AddHit(b, {Id::DownloadPacks}, area);
    }

    struct Item {
        enum class Kind { Switch, Divider, Pack } kind;
        Id id = Id::None;
        int index = -1;
        float h = kRow1;
    };
    std::vector<Item> items{{Item::Kind::Switch, Id::CustomTextures},
                            {Item::Kind::Divider, Id::None, -1, kDividerH}};
    for (int i = 0; i < static_cast<int>(m.packs.size()); i++) {
        const bool two = !m.packs[static_cast<std::size_t>(i)].detail.empty();
        items.push_back({Item::Kind::Pack, Id::TexturePack, i, two ? kRow2 : kRow1});
    }
    if (m.has_preload) {
        items.push_back({Item::Kind::Divider, Id::None, -1, kDividerH});
        items.push_back({Item::Kind::Switch, Id::TexturePreload});
    }

    const float top = c.y0 + kBarH + 8.0f;
    const Rect list{area.x0, top, area.x1, bottom};
    std::vector<float> heights;
    for (const Item& it : items) {
        heights.push_back(it.h);
    }
    const ListScroll s = Scroll(heights, list.H(), ScrollWanted());
    layout.max_scroll = s.max_scroll;
    layout.scroll_step = s.step;
    const bool on = m.custom_textures;
    kit.Clip(list);
    for (std::size_t n = 0; n < items.size(); n++) {
        const Item& it = items[n];
        const float y = top + s.tops[n] - s.scroll;
        if (y + it.h <= list.y0 || y >= list.y1 - 0.01f) {
            continue;
        }
        const Rect hits = y + it.h > list.y1 + 0.01f ? Rect{0.0f, 0.0f, 0.0f, 0.0f} : list;
        if (it.kind == Item::Kind::Divider) {
            kit.Fill({c.x0, y + 8.0f, c.x1, y + 9.0f}, 0.0f, Tok::kOutlineVariant);
            continue;
        }
        const Rect row{c.x0 - 12.0f, y, c.x1 + 12.0f, y + it.h};
        const float cy = row.Cy();
        const Target t{it.id, it.kind == Item::Kind::Pack ? it.index : -1};
        const bool enabled = !m.busy && (it.id == Id::CustomTextures || on);
        const State st = StateOf(t, enabled);
        const float op = enabled ? 1.0f : kDisabledContent;
        kit.StateLayer(row, 16.0f, Tok::kOnSurface, st);
        if (enabled) {
            AddHit(row, t, hits);
        }
        if (it.kind == Item::Kind::Switch) {
            const bool value = it.id == Id::CustomTextures ? m.custom_textures : m.preload;
            kit.Switch({c.x1 - kSwitchW, row.y0, c.x1, row.y1}, value, st);
            kit.TextMid(c.x0, cy, Type::Body, Tok::kOnSurface,
                        kit.Fit(Type::Body, LabelFor(it.id), c.W() - kSwitchW - kNameGap), 0, op);
            continue;
        }
        const TexturePackItem& p = m.packs[static_cast<std::size_t>(it.index)];
        Checkbox(kit, c.x0 + 12.0f, cy, p.active ? 2 : 0, enabled);
        const float tx = c.x0 + kLeading;
        float right = c.x1;
        if (p.can_delete) {
            const std::string label = LabelFor(Id::PackDelete);
            const float w = ButtonWidth(kit, label, false, 12.0f);
            const Rect b{c.x1 - w, cy - kButtonH * 0.5f, c.x1, cy + kButtonH * 0.5f};
            const bool can = !m.busy && !m.downloading;
            const Target dt{Id::PackDelete, it.index};
            kit.Button(b, ButtonStyle::Text, 0, label, StateOf(dt, can));
            if (can) {
                AddHit({b.x0, cy - 24.0f, b.x1, cy + 24.0f}, dt, hits);
            }
            right = b.x0 + 12.0f - kNameGap;
        }
        const NameChip chip = p.update ? NameChip::Update : ChipFor(p.verified, p.recommended);
        RowText(kit, tx, right, cy, p.name, chip, p.detail, false, op);
    }
    kit.ClearClip();
    DrawScrollbar(list, area.x1, s.content_h, s.max_scroll, s.scroll);
    DrawModsDialog(DialogFor());
}

void Painter::DrawPackDownloads(const Rect& area, float bottom) {
    const TexturesModel& m = model.textures;
    const Rect c{area.x0 + kPad, area.y0 + kTop, area.x1 - kPad, area.y1 - kPad};
    const Rect back{c.x0 - 12.0f, c.y0, c.x0 + 36.0f, c.y0 + kBarH};
    kit.StateLayer(back, 24.0f, Tok::kOnSurfaceVariant, StateOf({Id::TexturesBack}));
    kit.Icon(back.Cx(), back.Cy(), 24.0f, Sym::kArrowBack, false, Tok::kOnSurface);
    AddHit(back, {Id::TexturesBack}, area);
    kit.TextMid(back.x1 + 12.0f, back.Cy(), Type::Title, Tok::kOnSurface,
                LabelFor(Id::DownloadPacks));
    const float top = c.y0 + kBarH + 8.0f;
    const Rect list{area.x0, top, area.x1, bottom};
    if (m.downloads.empty()) {
        EmptyState(kit, {c.x0, top, c.x1, bottom}, Sym::kTexture, false, 0,
                   "No Packs for This Game", "");
        return;
    }
    std::vector<float> heights;
    for (const PackOffer& o : m.downloads) {
        heights.push_back(
            CatalogRowH(kit, PackTextRight(kit, o, c.x1) - c.x0, o.author, PackOfferParts(o)));
    }
    const ListScroll s = Scroll(heights, list.H(), ScrollWanted());
    layout.max_scroll = s.max_scroll;
    layout.scroll_step = s.step;
    kit.Clip(list);
    for (std::size_t i = 0; i < m.downloads.size(); i++) {
        const float y = top + s.tops[i] - s.scroll;
        const float rh = heights[i];
        if (y + rh <= list.y0 || y >= list.y1) {
            continue;
        }
        const PackOffer& o = m.downloads[i];
        const int idx = static_cast<int>(i);
        const Rect row{c.x0 - 12.0f, y, c.x1 + 12.0f, y + rh};
        const float cy = row.Cy();
        float right = c.x1;
        switch (o.state) {
        case PackOfferState::Download:
        case PackOfferState::Update:
        case PackOfferState::Failed:
        case PackOfferState::Unavailable: {
            const std::string label = PackButtonLabel(o);
            const float w = ButtonWidth(kit, label, false, 24.0f);
            const Rect b{c.x1 - w, cy - kButtonH * 0.5f, c.x1, cy + kButtonH * 0.5f};
            const bool on = !m.downloading && o.state != PackOfferState::Unavailable;
            kit.Button(b, ButtonStyle::Tonal, 0, label, StateOf({Id::PackDownload, idx}, on));
            if (on) {
                AddHit({b.x0, cy - 24.0f, b.x1, cy + 24.0f}, {Id::PackDownload, idx}, list);
            }
            right = b.x0;
            break;
        }
        case PackOfferState::Downloading: {
            const std::string label = LabelFor(Id::PackCancel);
            const float w = ButtonWidth(kit, label, false, 12.0f);
            const Rect b{c.x1 - w, cy - kButtonH * 0.5f, c.x1, cy + kButtonH * 0.5f};
            kit.Button(b, ButtonStyle::Text, 0, label, StateOf({Id::PackCancel, idx}));
            AddHit({b.x0, cy - 24.0f, b.x1, cy + 24.0f}, {Id::PackCancel, idx}, list);
            float x = b.x0 - 4.0f;
            // app-ui-rules: a percentage beside every bar, 0% until the first value.
            const int pct = std::clamp(o.percent, 0, 100);
            kit.TextMid(x, cy, Type::Label, Tok::kOnSurface, std::to_string(pct) + "%", 2);
            x -= kit.TextWidth(Type::Label, "100%") + 12.0f;
            RingValue(kit, x - 12.0f, cy, 24.0f, static_cast<float>(pct) / 100.0f);
            right = x - 24.0f;
            break;
        }
        case PackOfferState::Installed: {
            const std::string label = "Installed";
            const float w = ButtonWidth(kit, label, true, 12.0f);
            const Rect b{c.x1 - w + 12.0f, cy - kButtonH * 0.5f, c.x1 + 12.0f,
                         cy + kButtonH * 0.5f};
            kit.Button(b, ButtonStyle::Text, Sym::kCheck, label, State::Disabled);
            right = b.x0 + 12.0f;
            break;
        }
        }
        const float text_right = right - kNameGap;
        AddHit({row.x0, y, text_right, y + rh}, {Id::PackNote, idx}, list, RowTip(o.notes));
        const bool failed =
            o.state == PackOfferState::Failed || o.state == PackOfferState::Unavailable;
        CatalogRowText(kit, c.x0, text_right, row, o.name, ChipFor(o.verified, o.recommended),
                       o.author, PackOfferParts(o), failed ? 0 : std::string::npos);
    }
    kit.ClearClip();
    DrawScrollbar(list, area.x1, s.content_h, s.max_scroll, s.scroll);
}

// ---- The snackbar and the dialog ----

float Painter::DrawRestartSnackbar(const Rect& area, const std::string& text) {
    const Rect c{area.x0 + kPad, area.y0, area.x1 - kPad, area.y1};
    const Rect bar{c.x0, area.y1 - kSnackGap - kSnackH, c.x1, area.y1 - kSnackGap};
    kit.Fill(bar, 4.0f, Tok::kInverseSurface);
    const std::string action = LabelFor(Id::RestartGame);
    const float aw = kit.TextWidth(Type::Label, action) + 24.0f;
    const Rect a{bar.x1 - 8.0f - aw, bar.Cy() - 20.0f, bar.x1 - 8.0f, bar.Cy() + 20.0f};
    kit.StateLayer(a, 20.0f, kInversePrimary, StateOf({Id::RestartGame}));
    kit.TextMid(a.Cx(), bar.Cy(), Type::Label, kInversePrimary, action, 1);
    AddHit({a.x0, bar.y0, a.x1, bar.y1}, {Id::RestartGame}, area);
    kit.TextSized(bar.x0 + 16.0f, bar.Cy() + kit.CapHeightSized(16.0f, false) * 0.5f, 16.0f,
                  false, Tok::kInverseOnSurface, text.empty() ? std::string(kRestartText) : text);
    return bar.y0 - 8.0f;
}

float Painter::DrawActionSnackbar(const Rect& area, const std::string& text, Id action_id,
                                  float bottom) {
    const Rect c{area.x0 + kPad, area.y0, area.x1 - kPad, area.y1};
    const std::string action = LabelFor(action_id);
    const float aw = kit.TextWidth(Type::Label, action) + 24.0f;
    const float text_w = c.W() - 16.0f - 8.0f - aw - 8.0f;
    const auto lines = Wrap(kit, text, 16.0f, false, text_w, 2);
    const float h = lines.size() > 1 ? 68.0f : kSnackH;
    const float y1 = std::min(bottom, area.y1 - kSnackGap);
    const Rect bar{c.x0, y1 - h, c.x1, y1};
    kit.Fill(bar, 4.0f, Tok::kInverseSurface);
    const Rect a{bar.x1 - 8.0f - aw, bar.Cy() - 20.0f, bar.x1 - 8.0f, bar.Cy() + 20.0f};
    kit.StateLayer(a, 20.0f, kInversePrimary, StateOf({action_id}));
    kit.TextMid(a.Cx(), bar.Cy(), Type::Label, kInversePrimary, action, 1);
    AddHit({a.x0, bar.y0, a.x1, bar.y1}, {action_id}, area);
    const float lh = 20.0f;
    float ty = bar.Cy() - lh * static_cast<float>(lines.size()) * 0.5f;
    for (const std::string& l : lines) {
        kit.TextSized(bar.x0 + 16.0f, ty + lh * 0.5f + kit.CapHeightSized(16.0f, false) * 0.5f,
                      16.0f, false, Tok::kInverseOnSurface, l);
        ty += lh;
    }
    return bar.y0 - 8.0f;
}

void Painter::DrawModsDialog(const ModsDialog& d) {
    if (d.kind == ModsDialogKind::None) {
        return;
    }
    const Rect panel{0.0f, 0.0f, kPanelW, kPanelH};
    kit.Fill(panel, kPanelRadius, 0x000000, 0.32f);
    // Nothing under it is hit: only the dialog's buttons (Azahar's scrim hit).
    layout.hits.clear();
    layout.dialog = true;
    layout.hits.push_back({panel, {Id::Scrim}, {}, false});
    std::string headline, body, confirm;
    switch (d.kind) {
    case ModsDialogKind::BigDownload:
        headline = "Download " + d.other + "?";
        body = d.mod;
        confirm = "Download";
        break;
    case ModsDialogKind::DeletePack:
        headline = "Delete " + d.mod + "?";
        body = d.other.empty() ? std::string("You can download it again.") : d.other;
        confirm = "Delete";
        break;
    case ModsDialogKind::Mismatch:
        headline = kMayNotWorkTitle;
        body = d.mod;
        confirm = d.other;
        break;
    case ModsDialogKind::None:
        break;
    }
    constexpr float kW = 440.0f;
    constexpr float kP = 24.0f, kHead = 26.0f, kBody = 16.0f;
    const float tw = kW - kP * 2.0f;
    const auto head_lines = Wrap(kit, headline, kHead, false, tw, 3);
    const auto body_lines = Wrap(kit, body, kBody, false, tw, 7);
    const float head_lh = 32.0f, body_lh = 24.0f;
    const float h = kP + head_lh * static_cast<float>(head_lines.size()) + 16.0f +
                    body_lh * static_cast<float>(body_lines.size()) + 24.0f + kButtonH + kP;
    const Rect box{(kPanelW - kW) * 0.5f, (kPanelH - h) * 0.5f, (kPanelW + kW) * 0.5f,
                   (kPanelH + h) * 0.5f};
    kit.Fill(box, 28.0f, Tok::kSurfaceContainerHigh);
    float y = box.y0 + kP;
    for (const std::string& l : head_lines) {
        kit.TextSized(box.x0 + kP, y + head_lh * 0.5f + kit.CapHeightSized(kHead, false) * 0.5f,
                      kHead, false, Tok::kOnSurface, l);
        y += head_lh;
    }
    y += 16.0f;
    for (const std::string& l : body_lines) {
        kit.TextSized(box.x0 + kP, y + body_lh * 0.5f + kit.CapHeightSized(kBody, false) * 0.5f,
                      kBody, false, Tok::kOnSurfaceVariant, l);
        y += body_lh;
    }
    float right = box.x1 - kP + 12.0f;
    const float by = box.y1 - kP - kButtonH;
    const auto action = [&](Id id, const std::string& label) {
        const float w = ButtonWidth(kit, label, false, 12.0f);
        const Rect b{right - w, by, right, by + kButtonH};
        kit.Button(b, ButtonStyle::Text, 0, label, StateOf({id}));
        const float grow = std::max(0.0f, (48.0f - b.W()) * 0.5f);
        AddHit({b.x0 - grow, b.Cy() - 24.0f, b.x1 + grow, b.Cy() + 24.0f}, {id}, panel);
        right = b.x0 - 8.0f;
    };
    action(Id::DialogConfirm, confirm);
    action(Id::DialogCancel, "Cancel");
}

} // namespace

std::string LabelFor(Id id) {
    switch (id) {
    case Id::DownloadCheats:
        return "Download";
    case Id::InstallMods:
        return "Install Mods";
    case Id::ModRemove:
        return "Remove";
    case Id::ModInstall:
        return "Install";
    case Id::CustomTextures:
        return "Custom Textures";
    case Id::TexturePreload:
        return "Preload";
    case Id::RestartGame:
        return "Restart";
    case Id::DownloadPacks:
        return "Download Packs";
    case Id::PackDownload:
        return "Download";
    case Id::PackCancel:
        return "Cancel";
    case Id::PackDelete:
        return "Delete";
    case Id::UpdateNote:
        return "Update";
    case Id::CheatsOtherVersion:
        return "For Another Version";
    case Id::CheatGroup:
        return "Cheat Category";
    default:
        return {};
    }
}

const std::vector<std::string>& SegmentLabels() {
    static const std::vector<std::string> kModsSegments{"Cheats", "Mods", "Textures"};
    return kModsSegments;
}

ModsSegment ShownSegment(const ModsModel&, ModsSegment chosen) {
    return chosen;
}

Layout Paint(Kit& kit, const ModsView& v, const Pointing& p, const Rect& pane, bool draw) {
    Painter painter(kit, v, p, draw);
    painter.DrawMods(pane);
    return std::move(painter.layout);
}

} // namespace PSXR::VR::Mods
