// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR display: copied from Azahar VR src/frame_xr/qt_mirror/mirror_panel.h (release/v1.6.0-rc3 c00087c07).

// AzaharFrame
// Internal: the home panel, Azahar's own Qt window mirrored into VR. The Qt side
// (citra_qt/frame_mirror.cpp) captures the window into an RGBA image and turns the
// events this sends back into mouse and key input; this part (the XR thread, no Qt)
// shows the image on a quad, casts the controller rays at it and sends hover, clicks,
// wheel and Escape. Only while no game runs (no GPU work on the XR thread in a game).
//
// The controls are listed (and bound) at the top of mirror_panel.cpp: Trigger or A click,
// a short Right Stick Click right-clicks, B is back (Escape), Grip moves the panel, stick Y
// scrolls, Right Stick Click held 1 s puts the panel back.

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "vr/qt_mirror/frame_xr_shim.h" // PSXR display: frame_xr.h, overlays.h
#include "frame_xr/input/input_frame.h"
#include "vr/pointer/list_nav.h" // AzaharFrame gamelist

namespace FrameXr {

class MirrorPanel {
public:
    // Any thread.
    void SetHandler(std::function<void(const HomePanelEvent&)> handler);
    void SetImage(std::shared_ptr<const HomePanelImage> image);
    bool Enabled() const;
    /// AzaharFrame gamelist: the game list takes the D-pad, the left stick and A's double tap
    /// (FrameXr::SetHomePanelListNav). Any thread.
    void SetListNav(bool enabled) {
        list_nav_enabled.store(enabled, std::memory_order_relaxed);
    }
    bool ListNavEnabled() const {
        return list_nav_enabled.load(std::memory_order_relaxed);
    }
    /// Sends an event to the Qt side (any thread; Flat sends the game list's steps this way).
    void Send(const HomePanelEvent& e);

    /// XR thread, while no game runs: uploads a new image, handles the controllers,
    /// appends the panel quad; `cursor` gets the pointer dot's pose when the ray is on it.
    void Frame(XrSession session, VkFormat format, OverlayUploader& uploader,
               const FrameInfo& info, const Input::InputFrame& in, bool have_input,
               std::vector<Quad>& layers, std::optional<XrPosef>& cursor);
    /// XR thread: the panel is not shown (a game runs). Lets go of held buttons once.
    void Hide();
    /// XR thread: puts the panel here, this wide (its height follows the image); Right Stick
    /// Click brings it back here.
    void Place(const XrPosef& pose, float width_m);
    XrPosef Pose() const {
        return pose;
    }
    float Width() const {
        return width_m;
    }
    /// The panel's height for a width, from the newest image (3:2 before the first one).
    float HeightFor(float width) const;
    /// Where the panel is, and where Right Stick Click held puts it back (kept while the
    /// in-game menu moves the panel).
    struct Placement {
        XrPosef pose;
        XrPosef placed;
        float width; ///< as placed (the image's panel_scale is on top of it)
    };
    Placement GetPlacement() const {
        return {pose, placed_pose, base_width_m};
    }
    void SetPlacement(const Placement& p) {
        Place(p.placed, p.width);
        pose = p.pose;
    }
    /// XR thread, before the session ends.
    void Destroy(OverlayUploader& uploader);

private:
    void Pointer(const FrameInfo& info, const Input::InputFrame& in);

    mutable std::mutex mutex;
    std::function<void(const HomePanelEvent&)> handler;
    std::shared_ptr<const HomePanelImage> image;

    // XR thread.
    std::shared_ptr<const HomePanelImage> uploaded;
    OverlayChain chain{PSXR::VR::OverlayImage::Window}; // PSXR display: its overlay image
    XrPosef pose{{0, 0, 0, 1}, {0, 0, -2}};
    XrPosef placed_pose{{0, 0, 0, 1}, {0, 0, -2}};
    float width_m = 1.6f;      ///< as shown: base_width_m times panel_scale
    float base_width_m = 1.6f; ///< as placed
    float panel_scale = 1.0f;  ///< from the newest image (HomePanelImage::panel_scale)
    float height_m = 1.6f * 2.0f / 3.0f;
    float aspect = 2.0f / 3.0f; ///< height over width of the image
    bool shown = false;
    int active_hand = 1; // the hand that pulled its trigger last points
    bool trigger_down[2]{};
    bool grip_down[2]{};
    bool left_down = false;  // sent Press(Left) without its Release
    bool prev_a = false, prev_b = false, prev_stick_click = true;
    bool stick_click_valid = false; // a Right Stick Click in progress that may still act
    XrTime stick_click_since = 0;
    bool pointer_in = false; // sent Move without a Leave
    float last_u = -1.0f, last_v = -1.0f;
    // Click stickiness: a press keeps its point for kPressHoldNs whatever the ray does, then
    // while the ray stays within kSlop (a drag starts past it); after the release a second
    // press within kDoubleClickNs and kDoubleClickSlop lands on the same point, so double
    // clicks are recognised although a trigger pull jerks the ray.
    bool sticky = false;
    float sticky_u = 0.0f, sticky_v = 0.0f;
    XrTime sticky_until = 0;
    XrTime press_hold_until = 0; ///< AzaharFrame gamelist
    // AzaharFrame gamelist: the game list with the D-pad, the left stick and A's double tap.
    std::atomic<bool> list_nav_enabled{false};
    Input::ListNav list_nav;
    float wheel_acc = 0.0f;
    XrTime last_time = 0;
    // Panel drag with a grip.
    int drag_hand = -1;
    float drag_t = 0.0f;
    Input::Vec3f drag_offset; // panel centre minus the grabbed point
    std::optional<XrPosef> cursor_pose;
};

} // namespace FrameXr
