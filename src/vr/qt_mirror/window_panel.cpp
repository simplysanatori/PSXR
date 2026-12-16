// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/qt_mirror/window_panel.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

#include "vr/keyboard/keyboard_panel.h"
#include "vr/log.h"
#include "frame_xr/input/geometry.h"
#include "vr/qt_mirror/mirror_panel.h"

namespace FrameXr {

namespace {
MirrorPanel g_mirror;
std::atomic<bool> g_menu_window{false};
} // namespace

// Azahar's frame_xr.h entry points (app.cpp -> VrUi), on the one panel.
void SetHomePanel(std::function<void(const HomePanelEvent&)> on_event) {
    g_mirror.SetHandler(std::move(on_event));
}
void SetHomePanelImage(std::shared_ptr<const HomePanelImage> image) {
    g_mirror.SetImage(std::move(image));
}
void SetHomePanelListNav(bool enabled) {
    g_mirror.SetListNav(enabled);
}
void SetInGameMenuWindow(bool window) {
    g_menu_window = window;
}

} // namespace FrameXr

namespace PSXR::VR::WindowPanel {

namespace Fx = FrameXr::Input;

namespace {

// XR thread.
FrameXr::KeyboardPanel g_keyboard;
FrameXr::OverlayUploader g_uploader;
FrameXr::MirrorPanel::Placement g_home{};
bool g_home_saved = false;
bool g_dot_sent = false;
std::vector<uint32_t> g_dot;

// Azahar VR controls.cpp: the pointer dot (kDotSize, MakeDot), a white dot with a dark rim,
// premultiplied alpha, sRGB values.
constexpr uint32_t kDotSize = 64;
std::vector<uint32_t> MakeDot() {
    std::vector<uint32_t> px(kDotSize * kDotSize);
    const float c = (kDotSize - 1) / 2.0f;
    const float r = kDotSize / 2.0f - 1.0f;
    for (uint32_t y = 0; y < kDotSize; y++) {
        for (uint32_t x = 0; x < kDotSize; x++) {
            const float d = std::hypot(x - c, y - c);
            const float alpha = std::clamp(r - d, 0.0f, 1.0f);
            const float white = std::clamp(r * 0.72f - d, 0.0f, 1.0f);
            const float v = white * 255.0f + (1.0f - white) * 40.0f;
            const uint32_t g = static_cast<uint32_t>(v * alpha);
            const uint32_t a = static_cast<uint32_t>(alpha * 255.0f);
            px[y * kDotSize + x] = g | (g << 8) | (g << 16) | (a << 24);
        }
    }
    return px;
}

Fx::Posef ToInput(const XrPosef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}
XrPosef ToXr(const Fx::Posef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

// A quad of the panels into its slot.
void Put(const FrameXr::Quad& q, FrameOverlay* out) {
    OverlayImage image;
    if (!FrameXr::ChainImage(q.swapchain, &image)) {
        return;
    }
    int slot = -1;
    switch (image) {
    case OverlayImage::Window: slot = kQuadWindow; break;
    case OverlayImage::KbKeys: slot = kQuadKbKeys; break;
    case OverlayImage::KbPill: slot = kQuadKbBar; break;
    case OverlayImage::KbRing: slot = kQuadKbRing; break;
    default: return;
    }
    OverlayQuad& o = out->quads[static_cast<size_t>(slot)];
    o.visible = q.visible;
    o.image = image;
    o.pose = q.pose;
    o.width_m = q.size.width;
    o.height_m = q.size.height;
    o.rect = q.image_rect;
}

// Azahar VR's AddCursor: a hair in front of the panel so it is not hidden by it.
void Dot(int slot, const XrPosef& pose, float size_m, FrameOverlay* out) {
    OverlayQuad& q = out->quads[static_cast<size_t>(slot)];
    q.visible = true;
    q.image = OverlayImage::Dot;
    q.pose = pose;
    const Fx::Vec3f forward = Fx::Rotate(ToInput(pose).orientation, {0, 0, 0.005f});
    q.pose.position.x += forward.x;
    q.pose.position.y += forward.y;
    q.pose.position.z += forward.z;
    q.width_m = q.height_m = size_m;
    q.rect = {{0, 0}, {static_cast<int32_t>(kDotSize), static_cast<int32_t>(kDotSize)}};
}

} // namespace

bool Enabled() {
    return FrameXr::g_mirror.Enabled();
}

void CursorDot(const XrPosef& pose, float size_m, FrameOverlay* out) {
    if (!g_dot_sent) {
        g_dot_sent = true;
        g_dot = MakeDot();
        out->upload[static_cast<int>(OverlayImage::Dot)] = {g_dot.data(), kDotSize, kDotSize};
    }
    Dot(kQuadDot + 1, pose, size_m, out);
}

bool MenuWindow() {
    return FrameXr::g_menu_window;
}

void ClearMenuWindow() {
    FrameXr::g_menu_window = false;
}

Shown Frame(const FrameInput& in, const Fx::InputFrame& input, bool have_input, FrameOverlay* out,
            float dot_m) {
    using FrameXr::g_mirror;
    g_uploader.SetFrame(out);
    if (!g_dot_sent) {
        g_dot_sent = true;
        g_dot = MakeDot();
        out->upload[static_cast<int>(OverlayImage::Dot)] = {g_dot.data(), kDotSize, kDotSize};
    }
    FrameXr::FrameInfo info;
    info.display_time = in.now_ns;
    info.display_period = in.display_period_ns;
    info.should_render = true;
    // Azahar's WindowFrame: the keyboard takes its input first and hides the hands it has from
    // the window; its quads go over the window's, and only once the window shows.
    Fx::InputFrame window_in = input;
    std::vector<FrameXr::Quad> keyboard_layers;
    std::optional<XrPosef> keyboard_cursor;
    const float width = g_mirror.Width();
    g_keyboard.Frame(XR_NULL_HANDLE, VK_FORMAT_UNDEFINED, g_uploader, info, input, have_input,
                     {g_mirror.Pose(), width, g_mirror.HeightFor(width)}, window_in,
                     keyboard_layers, keyboard_cursor);
    std::vector<FrameXr::Quad> layers;
    std::optional<XrPosef> cursor;
    g_mirror.Frame(XR_NULL_HANDLE, VK_FORMAT_UNDEFINED, g_uploader, info, window_in, have_input,
                   layers, cursor);
    Shown shown;
    if (layers.empty()) {
        return shown; // no window yet (no image), nor a keyboard
    }
    for (const FrameXr::Quad& q : layers) {
        Put(q, out);
    }
    for (const FrameXr::Quad& q : keyboard_layers) {
        Put(q, out);
        OverlayImage image;
        if (FrameXr::ChainImage(q.swapchain, &image) && image == OverlayImage::KbKeys) {
            shown.keyboard_visible = true;
            shown.keyboard_pose = q.pose;
            shown.keyboard_width_m = q.size.width;
            shown.keyboard_height_m = q.size.height;
        }
    }
    int dot = kQuadDot;
    if (cursor) {
        Dot(dot++, *cursor, dot_m, out);
    }
    if (keyboard_cursor) {
        Dot(dot++, *keyboard_cursor, dot_m, out);
    }
    shown.visible = true;
    shown.pose = g_mirror.Pose();
    shown.width_m = g_mirror.Width();
    shown.height_m = g_mirror.HeightFor(shown.width_m);
    shown.cursor = cursor;
    shown.keyboard_cursor = keyboard_cursor;
    return shown;
}

void Hide() {
    FrameXr::g_mirror.Hide();
    g_keyboard.Hide();
}

void PlaceForMenu(const Fx::InputFrame& input, float d) {
    using FrameXr::g_mirror;
    if (!g_home_saved) {
        g_home = g_mirror.GetPlacement();
        g_home_saved = true;
    }
    // Azahar's EnterMenu: in front of the head (level), `d` ahead, 0.8 m wide per metre.
    const Fx::Vec3f head = input.head_active ? input.head.position : Fx::Vec3f{0, 0, 0};
    Fx::Vec3f forward = input.head_active ? Fx::Rotate(input.head.orientation, {0, 0, -1})
                                          : Fx::Vec3f{0, 0, -1};
    forward.y = 0.0f;
    forward = Fx::Length(forward) > 1e-3f ? Fx::Normalized(forward) : Fx::Vec3f{0, 0, -1};
    const Fx::Vec3f at = head + forward * d;
    const Fx::Posef pose{Fx::FaceViewer(at, head, {0, 1, 0}), at};
    g_mirror.Place(ToXr(pose), 0.8f * d);
}

void Restore() {
    if (g_home_saved) {
        FrameXr::g_mirror.SetPlacement(g_home);
        g_home_saved = false;
    }
}

bool FlatListFrame(bool dpad_up, bool dpad_down, float stick_y, bool a, int64_t now_ns,
                   bool allowed) {
    using FrameXr::g_mirror;
    static FrameXr::Input::ListNav flat_list_nav;
    const bool takes = allowed && g_mirror.Enabled() && g_mirror.ListNavEnabled();
    const FrameXr::Input::ListNav::Result list =
        flat_list_nav.Update(takes, dpad_up, dpad_down, stick_y, a, now_ns);
    if (list.step != 0) {
        FrameXr::HomePanelEvent e{FrameXr::HomePanelEvent::Type::ListStep};
        e.step = list.step;
        g_mirror.Send(e);
    }
    if (list.activate) {
        g_mirror.Send({FrameXr::HomePanelEvent::Type::ListStart});
    }
    return takes;
}

void Destroy() {
    FrameXr::g_mirror.Destroy(g_uploader);
    g_keyboard.Destroy(g_uploader);
    g_dot_sent = false;
}

} // namespace PSXR::VR::WindowPanel
