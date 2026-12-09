// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR vr-menu: what the session hands the shell (menu, pointer, pad) each frame, and what it
// shows for it. Plain structs only: the session knows nothing of the menu or the pad filter.

#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "vr/pointer/input_frame.h"
#include "vr/xr_includes.h"

namespace PSXR::VR {

/// The CPU pictures an overlay can show, each in its own swapchain.
enum class OverlayImage : int {
    Panel, ///< the menu
    Beam,  ///< the beam art (vr/pointer/beam.h), uploaded once
    Toast, ///< PSXR desktop: a short message ("Immersive Mode: On")
    Count,
};
constexpr int kOverlayImages = static_cast<int>(OverlayImage::Count);

/// A picture to upload: premultiplied RGBA8, R in the low byte, rows top down (ui::Canvas).
struct OverlayPixels {
    const uint32_t* pixels = nullptr; ///< null: unchanged; else valid until the frame's uploads
    uint32_t width = 0, height = 0;
    /// The picture shown before is out of date (a menu opened again): nothing shows until this
    /// one is copied.
    bool fresh = false;
    /// With no pixels: the swapchain and staging memory for this size are made now, before the
    /// first picture (whose frame then only copies).
    bool prepare = false;
};

/// A quad in LOCAL space over the game's screen.
struct OverlayQuad {
    bool visible = false;
    OverlayImage image = OverlayImage::Panel;
    XrPosef pose{{0, 0, 0, 1}, {0, 0, 0}};
    float width_m = 0.0f, height_m = 0.0f;
    XrRect2Di rect{}; ///< pixels of the image shown; zero size: all of it
};

constexpr int kOverlayQuads = 4; ///< the panel, two beams and a toast

struct FrameOverlay {
    std::array<OverlayPixels, kOverlayImages> upload{};
    std::array<OverlayQuad, kOverlayQuads> quads{}; ///< drawn in this order, after the screen
    /// The game's screen goes in front of the head as it is now (Reset Position).
    bool recentre_screen = false;
};

/// One frame's input.
struct FrameInput {
    const FrameXr::Input::InputFrame* input = nullptr;
    bool have_input = false; ///< synced this frame (the session is FOCUSED)
    std::string profile;     ///< the interaction profile's path, empty for none
    int64_t now_ns = 0;      ///< steady clock
    uint64_t frame = 0;      ///< XR frames since the session began
    bool passthrough_ok = false; ///< Background Passthrough can show (PSXR android: Meta's, HTC's)
};

class FrameHooks {
public:
    virtual ~FrameHooks() = default;
    /// The XR thread, every frame between xrBeginFrame and xrEndFrame, before the screen's
    /// layers are put together. `out` starts empty every frame.
    virtual void OnFrame(const FrameInput& in, FrameOverlay* out) = 0;
};

} // namespace PSXR::VR
