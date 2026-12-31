// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR display: see hud_toast.h. The drawing and placing are Azahar VR's hud.cpp (DrawToastLine,
// ToastLineWidth, DrawRow, ToastQuad, BringInFront, InView) and vis/shader_badge.cpp (OnScreen,
// CurveLift), vis/autosave_label.cpp (PointInView), c00087c07; each toast drawn into its own
// picture (Azahar's are rows of one atlas made when the session starts).

#include "vr/ui/hud_toast.h"
#include "vr/log.h"

#include "frame_xr/input/geometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace PSXR::VR::UI
{
namespace
{
namespace Fx = FrameXr::Input;
namespace ToastFit = FrameXr::ToastFit;
namespace ToastDepth = FrameXr::ToastDepth;
using FrameXr::ToastTime;

constexpr uint32_t kToastWidth = ToastFit::kAtlasW;
constexpr uint32_t kToastHeight = ToastFit::kRowPx;
constexpr float kToastDistance = 0.9f; // metres ahead of the head
constexpr float kToastDrop = 0.25f;    // metres below eye level

// vis/shader_badge.h: the toast in the screen's corner, over the screen's height, and its inset.
constexpr float kScreenInset = 0.03f;
constexpr float kCornerHeight = 0.1f; // Badge::kToastHeight
constexpr float kLift = 0.003f;
constexpr float kCurveClear = 0.002f;
constexpr float kInViewMarginDeg = 5.0f; // hud.cpp InView

/// Azahar's own toasts (frame_xr.h Toast, hud.cpp ToastText): they go in the corner. Autosaved is
/// one of them but never goes there (PSXR has no autosave).
constexpr std::array<const char*, 8> kOwnToasts{
    "Quick Saved",  "Quick Loaded", "No Quick Save",           "Fast Forward",
    "Normal Speed", "Left Stick: D-Pad", "Left Stick: Circle Pad",
    "Left Stick: Stick", // PSXR's name for Circle Pad
};

bool OwnToast(const std::string& text) {
    return std::any_of(kOwnToasts.begin(), kOwnToasts.end(),
                       [&](const char* t) { return text == t; });
}

Fx::Posef ToInput(const XrPosef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

XrPosef ToXr(const Fx::Posef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

// A line of a toast centred on `cx`. The font has no degree sign, so a "°" in the text is
// drawn as a small ring.
void DrawToastLine(frame_xr::ui::Canvas& canvas, int font, float cx, float baseline,
                   const std::string& text, const frame_xr::ui::Color& color) {
    namespace ui = frame_xr::ui;
    const std::size_t deg = text.find("\xC2\xB0");
    if (deg == std::string::npos) {
        canvas.Text(cx, baseline, font, text.c_str(), color, 1);
        return;
    }
    const float k = font == ui::kFontLarge ? 1.0f : 0.7f; // 40 and 28 px fonts
    const std::string before = text.substr(0, deg);
    const std::string after = text.substr(deg + 2);
    const float ring_r = 5.5f * k, ring_w = 15.0f * k;
    const float w_before = ui::TextWidth(font, before.c_str());
    const float w_after = ui::TextWidth(font, after.c_str());
    float x = cx - (w_before + ring_w + w_after) / 2.0f;
    canvas.Text(x, baseline, font, before.c_str(), color);
    x += w_before;
    const float rx = x + ring_w / 2.0f, ry = baseline - 24.0f * k;
    canvas.StrokeRoundRect(rx - ring_r, ry - ring_r, rx + ring_r, ry + ring_r, ring_r, 3.0f * k,
                           color);
    canvas.Text(x + ring_w, baseline, font, after.c_str(), color);
}

// The width of a toast line ("°" as the ring).
float ToastLineWidth(int font, const std::string& text) {
    namespace ui = frame_xr::ui;
    const std::size_t deg = text.find("\xC2\xB0");
    if (deg == std::string::npos) {
        return ui::TextWidth(font, text.c_str());
    }
    const float k = font == ui::kFontLarge ? 1.0f : 0.7f;
    return ui::TextWidth(font, text.substr(0, deg).c_str()) + 15.0f * k +
           ui::TextWidth(font, text.substr(deg + 2).c_str());
}

// One toast: the rounded box, as wide as the text needs (toast_fit.h), and the text centred in
// it; one line in the large font, else two in the small one. PSXR: one row as wide as Azahar's
// atlas (one picture size, so its swapchain is made once); the quad shows the box only.
ToastFit::Box DrawToast(frame_xr::ui::Canvas& canvas, const std::string& text) {
    namespace ui = frame_xr::ui;
    ui::InitFonts();
    std::vector<std::string> lines;
    const ToastFit::Box box =
        ToastFit::Fit(ToastLineWidth(ui::kFontLarge, text), [&] {
            lines = ui::WrapText(ui::kFontSmall, text,
                                 static_cast<float>(kToastWidth) - 2.0f * ToastFit::kPadPx, 2);
            float w = 0.0f;
            for (const std::string& l : lines) {
                w = std::max(w, ToastLineWidth(ui::kFontSmall, l));
            }
            return w;
        });
    canvas.Init(static_cast<int>(kToastWidth), static_cast<int>(kToastHeight));
    canvas.Clear({0.0f, 0.0f, 0.0f, 0.0f});
    const float top = 0.0f;
    const float w = static_cast<float>(box.box_px);
    canvas.RoundRect(2, top + 2, w - 2, top + kToastHeight - 2, 36, ui::rgb(28, 28, 34, 0.92f));
    const ui::Color white = ui::rgb(240, 240, 245);
    if (!box.two_lines) {
        DrawToastLine(canvas, ui::kFontLarge, w / 2.0f, top + 62, text, white);
    } else if (lines.size() == 1) {
        DrawToastLine(canvas, ui::kFontSmall, w / 2.0f, top + 58, lines[0], white);
    } else if (lines.size() >= 2) {
        DrawToastLine(canvas, ui::kFontSmall, w / 2.0f, top + 40, lines[0], white);
        DrawToastLine(canvas, ui::kFontSmall, w / 2.0f, top + 78, lines[1], white);
    }
    return box;
}

// PSXR achievements: a card: the toast's box and row, the picture at its left.
ToastFit::Box DrawCard(frame_xr::ui::Canvas& canvas, const HudToast::Card& card) {
    namespace ui = frame_xr::ui;
    ui::InitFonts();
    constexpr float kPicture = 72.0f, kGap = 18.0f, kLeft = 14.0f;
    const auto& pic = card.picture;
    const bool has_picture = pic && pic->w > 0 && pic->h > 0 &&
                             pic->rgba.size() >= static_cast<std::size_t>(pic->w) * static_cast<std::size_t>(pic->h) * 4;
    const float x0 = has_picture ? kLeft + kPicture + kGap : ToastFit::kPadPx;
    const float room = static_cast<float>(kToastWidth) - x0 - ToastFit::kPadPx;
    const auto fit = [&](int font, const std::string& text) {
        const std::vector<std::string> lines = ui::WrapText(font, text, room, 1);
        return lines.empty() ? std::string{} : lines[0];
    };
    int title_font = ui::kFontLarge;
    if (ui::TextWidth(title_font, card.title.c_str()) > room) {
        title_font = ui::kFontSmall;
    }
    const std::string title = fit(title_font, card.title), detail = fit(ui::kFontSmall, card.detail);
    const float need = std::max(ui::TextWidth(title_font, title.c_str()), ui::TextWidth(ui::kFontSmall, detail.c_str()));
    // (Fit adds its padding on both sides; the picture takes more of the left one)
    const ToastFit::Box box = ToastFit::Fit(need + x0 - ToastFit::kPadPx, [&] { return need; });
    canvas.Init(static_cast<int>(kToastWidth), static_cast<int>(kToastHeight));
    canvas.Clear({0.0f, 0.0f, 0.0f, 0.0f});
    canvas.RoundRect(2, 2, static_cast<float>(box.box_px) - 2, kToastHeight - 2, 36, ui::rgb(28, 28, 34, 0.92f));
    if (has_picture) {
        const float y = (static_cast<float>(kToastHeight) - kPicture) * 0.5f;
        canvas.BlitRGBA(pic->rgba.data(), pic->w, pic->h, kLeft, y, kLeft + kPicture, y + kPicture, true, 14.0f);
    }
    const ui::Color white = ui::rgb(240, 240, 245);
    if (detail.empty()) {
        canvas.Text(x0, title_font == ui::kFontLarge ? 62.0f : 58.0f, title_font, title.c_str(), white);
    } else {
        canvas.Text(x0, 46.0f, title_font, title.c_str(), white);
        canvas.Text(x0, 80.0f, ui::kFontSmall, detail.c_str(), ui::rgb(200, 200, 210));
    }
    return box;
}

struct Placed {
    Fx::Posef pose;
    float width = 0.0f;
    float height = 0.0f;
};

float CurveLift(float badge_width, float curve_radius) {
    if (curve_radius <= 0.0f) {
        return kLift;
    }
    return badge_width * badge_width / (8.0f * curve_radius) + kCurveClear;
}

// vis/shader_badge.cpp OnScreen: the top-right corner of the screen (below = 0).
Placed OnScreen(const Fx::Posef& screen, float width, float height, float curve_radius,
                float aspect, float share) {
    Placed out;
    const float inset = height * kScreenInset;
    out.height = height * share;
    out.width = out.height * aspect;
    const float room = width - 2.0f * inset;
    if (out.width > room && room > 0.0f) {
        const float s = room / out.width;
        out.width *= s;
        out.height *= s;
    }
    // In the screen's own axes, from its centre.
    const float x = width * 0.5f - inset - out.width * 0.5f;
    const float y = height * 0.5f - inset - out.height * 0.5f;
    Fx::Vec3f local{x, y, kLift};
    Fx::Quatf turn{};
    if (curve_radius > 0.0f) {
        const float phi = x / curve_radius;
        const float r = curve_radius - CurveLift(out.width, curve_radius);
        local = {r * std::sin(phi), y, curve_radius - r * std::cos(phi)};
        turn = {0.0f, std::sin(-phi * 0.5f), 0.0f, std::cos(-phi * 0.5f)};
    }
    out.pose.orientation = Fx::Normalized(Fx::Multiply(screen.orientation, turn));
    out.pose.position = Fx::Transform(screen, local);
    return out;
}

// vis/autosave_label.cpp PointInView.
bool PointInView(const XrView& eye, const Fx::Vec3f& point, float margin_deg) {
    const Fx::Vec3f p = Fx::Transform(Fx::Inverse(ToInput(eye.pose)), point);
    if (p.z > -0.05f) {
        return false; // behind, or at the eye
    }
    const float h = std::atan2(p.x, -p.z);
    const float v = std::atan2(p.y, -p.z);
    const float m = margin_deg * 3.14159265f / 180.0f;
    return h >= eye.fov.angleLeft + m && h <= eye.fov.angleRight - m &&
           v >= eye.fov.angleDown + m && v <= eye.fov.angleUp - m;
}

// hud.cpp InView: both eyes see all of it.
bool InView(const FrameInput& in, const Placed& p) {
    if (!in.eyes_valid) {
        return false;
    }
    for (int e = 0; e < 2; e++) {
        for (const float sx : {-0.5f, 0.5f}) {
            for (const float sy : {-0.5f, 0.5f}) {
                const Fx::Vec3f c = Fx::Transform(p.pose, {sx * p.width, sy * p.height, 0});
                if (!PointInView(in.eyes[e], c, kInViewMarginDeg)) {
                    return false;
                }
            }
        }
    }
    return true;
}
}  // namespace

void HudToast::Show(const std::string& text, ToastTime time) {
    std::scoped_lock lock{mutex};
    request = text;
    request_time = time;
    requested = true;
}

void HudToast::ShowCard(Card card) {
    std::scoped_lock lock{mutex};
    card.at = std::chrono::steady_clock::now();
    if (cards.size() < 16) {
        cards.push_back(std::move(card));
    }
}

void HudToast::Hide(const std::string& text) {
    std::scoped_lock lock{mutex};
    if (requested && request == text) {
        requested = false; // not shown yet: never
    }
    hide_request = text;
    hide_requested = true;
}

void HudToast::Clear() {
    std::scoped_lock lock{mutex};
    requested = false;
    cards.clear();
    clear_requested = true;
}

void HudToast::Frame(const FrameInput& in, FrameOverlay* out) {
    const bool head_valid = in.have_input && in.input && in.input->head_active;
    const int64_t time = in.now_ns;
    std::string text;
    ToastTime text_time = ToastTime::Short;
    bool has_text = false;
    bool has_card = false;
    if (showing && time - since_ns > length_ns) {
        showing = false;
    }
    {
        std::scoped_lock lock{mutex};
        if (std::exchange(clear_requested, false)) {
            showing = false;
        }
        // A toast taken back (HideToastText), if it is the one.
        if (hide_requested) {
            hide_requested = false;
            if (showing && shown_text == hide_request) {
                showing = false;
            }
        }
        if (requested && head_valid) {
            text = std::move(request);
            text_time = request_time;
            requested = false;
            has_text = true;
            if (showing && card_showing && !shown_card.passing && time - since_ns < length_ns / 2) {
                cards.push_front(std::move(shown_card)); // again, after the text
            }
        }
        const auto late = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        std::erase_if(cards, [&](const Card& c) { return c.passing && c.at < late; });
        if (!has_text && !showing && !cards.empty() && head_valid) {
            shown_card = std::move(cards.front());
            cards.pop_front();
            has_card = true;
        }
    }
    // In front of where you look now, level, and it stays there.
    const auto ahead = [&] {
        const Fx::Quatf q = in.input->head.orientation;
        const float fx = -2.0f * (q.x * q.z + q.w * q.y);
        const float fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
        const float yaw = std::atan2(-fx, -fz);
        const float len = std::max(std::hypot(fx, fz), 1e-4f);
        const Fx::Vec3f h = in.input->head.position;
        XrPosef p;
        p.orientation = {0.0f, std::sin(yaw / 2), 0.0f, std::cos(yaw / 2)};
        p.position = {h.x + fx / len * kToastDistance, h.y - kToastDrop,
                      h.z + fz / len * kToastDistance};
        return p;
    };
    // The place in the screen's corner (Azahar's Primary Screen).
    const auto corner_place = [&] {
        return OnScreen(ToInput(in.screen.pose), in.screen.width_m, in.screen.height_m,
                        in.screen.curve_radius_m,
                        static_cast<float>(box.box_px) / static_cast<float>(kToastHeight),
                        kCornerHeight);
    };
    if (has_card) {
        box = DrawCard(canvas, shown_card);
        OverlayPixels& up = out->upload[static_cast<int>(OverlayImage::Toast)];
        up.pixels = canvas.px.data();
        up.width = static_cast<uint32_t>(canvas.w);
        up.height = static_cast<uint32_t>(canvas.h);
        up.fresh = true;
        own_kind = true; // a text after it takes its own place
        card_showing = true;
        corner = in.screen.visible && InView(in, corner_place());
        pose = ahead();
        ease.Reset();
        showing = true;
        shown_text.clear();
        since_ns = time;
        length_ns = ToastFit::DurationNs(shown_card.time);
        VR_LOG_INFO("xr: card \"%s\" (%s)%s %s, %.1f s", shown_card.title.c_str(), shown_card.detail.c_str(),
                    shown_card.picture ? " with a picture" : "", corner ? "in the screen's corner" : "ahead",
                    length_ns / 1e9);
    }
    if (has_text) {
        card_showing = false;
        const bool own = OwnToast(text);
        // Nudged again while a text toast shows: it stays where it is, with the new text.
        const bool showing_text = showing && !own_kind && !own && time - since_ns <= length_ns;
        box = DrawToast(canvas, text);
        OverlayPixels& up = out->upload[static_cast<int>(OverlayImage::Toast)];
        up.pixels = canvas.px.data();
        up.width = static_cast<uint32_t>(canvas.w);
        up.height = static_cast<uint32_t>(canvas.h);
        up.fresh = true;
        own_kind = own;
        corner = own && in.screen.visible && InView(in, corner_place());
        if (!showing_text) {
            pose = ahead();
            ease.Reset(); // a new place, a new depth
        }
        showing = true;
        shown_text = text;
        since_ns = time;
        length_ns = ToastFit::DurationNs(own ? ToastTime::Brief : text_time);
        VR_LOG_INFO("xr: toast \"%s\" %s, %.1f s", text.c_str(),
                    corner ? "in the screen's corner" : "ahead", length_ns / 1e9);
    }
    if (showing && time - since_ns > length_ns) {
        showing = false;
    }
    if (!showing) {
        return;
    }
    OverlayQuad& q = out->quads[kQuadToast];
    q.visible = true;
    q.image = OverlayImage::Toast;
    q.pose = pose;
    q.width_m = box.width_m;
    q.height_m = box.height_m;
    q.rect = {{0, 0}, {static_cast<int32_t>(box.box_px), static_cast<int32_t>(kToastHeight)}};
    if (corner && in.screen.visible) {
        const Placed p = corner_place();
        q.pose = ToXr(p.pose);
        q.width_m = p.width;
        q.height_m = p.height;
        return;
    }
    corner = false; // no such screen now: ahead, as it was when it appeared
    // In front of the screen it is over (BringInFront).
    if (head_valid && in.screen.visible) {
        Fx::PanelQuad screen;
        screen.pose = ToInput(in.screen.pose);
        screen.width_m = in.screen.width_m;
        screen.height_m = in.screen.height_m;
        screen.curve_radius = in.screen.curve_radius_m;
        screen.visible = true;
        const Fx::Vec3f eye = in.input->head.position;
        const Fx::Posef at = ToInput(q.pose);
        const float k = ease.Step(ToastDepth::NearScale(eye, at, q.width_m, q.height_m, {screen}), time);
        if (k < 1.0f) {
            const Fx::Vec3f p = eye + (at.position - eye) * k;
            q.pose.position = {p.x, p.y, p.z};
            q.width_m *= k;
            q.height_m *= k;
        }
        if ((k < 1.0f) != nearer_logged) {
            nearer_logged = k < 1.0f;
            if (k < 1.0f) {
                VR_LOG_INFO("xr: toast brought nearer, %.2f of its distance, in front of the screens", k);
            } else {
                VR_LOG_INFO("xr: toast at its own distance");
            }
        }
    } else {
        ease.Reset();
    }
}
}  // namespace PSXR::VR::UI
