// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR vr-menu: what the session hands the shell (menu, pointer, pad) each frame, and what it
// shows for it. Plain structs only: the session knows nothing of the menu or the pad filter.

#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "frame_xr/input/input_frame.h"
#include "vr/stereo/immersive_window.h"
#include "vr/xr_includes.h"

namespace PSXR::VR {

/// The CPU pictures an overlay can show, each in its own swapchain.
enum class OverlayImage : int {
    Panel, ///< the menu
    Beam,  ///< the beam art (vr/pointer/beam.h), uploaded once
    Toast, ///< PSXR desktop: a short message ("Immersive Mode: On")
    Stats, ///< PSXR display: the stats panel, In Front or On Wrist (vr/shell/stats_overlay.h)
    Window, ///< PSXR display: PSXR's Qt window in the headset (vr/shell/window_panel.h)
    Dot,    ///< PSXR display: the pointer dot where a beam meets a screen or panel
    KbKeys, ///< PSXR display: the headset keyboard's keys (vr/keyboard), under the window
    KbRing, ///< ... the ring on the key under the beam
    KbPill, ///< ... its move bar
    /// PSXR next-picture: the Background (Azahar VR's hud.cpp): 16 x 16 clear for Passthrough's
    /// square (a projection layer under the alpha blend mode), or the Key Colour for Chroma Key's
    /// quad. The session uploads it itself.
    Backdrop,
    /// PSXR next-picture: Black Frame Insertion's backing (Azahar VR's Hud::BackingImage): 16 x 16
    /// opaque black, under each eye's screen while it is in effect. The session uploads it.
    Backing,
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

/// The panel, two beams and a toast (vr-menu); PSXR display: the stats, the Qt window, the headset
/// keyboard (keys, bar, ring) and two dots. Their slots, in drawing order (the later over the
/// earlier). PSXR next-visuals: the stats after the window and the menu, as Azahar VR's (over
/// them: On Wrist held up in front of the menu shows).
constexpr int kQuadWindow = 0;
constexpr int kQuadKbKeys = 1;
constexpr int kQuadKbBar = 2;
constexpr int kQuadKbRing = 3;
constexpr int kQuadPanel = 4;
constexpr int kQuadStats = 5;
constexpr int kQuadBeam = 6; ///< + hand (0 left, 1 right)
constexpr int kQuadDot = 8;  ///< + hand
constexpr int kQuadToast = 10;
constexpr int kOverlayQuads = 11;

/// PSXR display: a grip moved or sized the game's screen (Azahar VR's screen grab, vr/shell/
/// screen_grab.h). LOCAL space.
struct ScreenMove {
    bool active = false;
    XrPosef pose{{0, 0, 0, 1}, {0, 0, 0}}; ///< the screen's middle, facing the viewer
    float height_m = 0.0f;                 ///< its height (its width follows the game's shape)
    bool clear = false; ///< back to the settings' place (a game with no place of its own saved)
};

/// PSXR next-visuals: Show Controllers (Azahar VR's Visuals::Frame hands for ControllerModels):
/// the Steam Frame controllers' models the session draws this frame (vis/controller_pass.h).
struct ControllerHand {
    bool shown = false;
    XrPosef aim{{0, 0, 0, 1}, {0, 0, 0}}; ///< LOCAL, at the frame's display time
    float fade = 1.0f;                     ///< HandActivity::Model
    std::array<float, 32> input{};         ///< model_file.h ModelInputs (trigger, stick, buttons)
};
struct ControllerFrame {
    bool wanted = false; ///< Show Controllers on and the Background not the room (layer_plan.h)
    uint32_t choice = 3; ///< Controllers in Front of Screen (model_plane.h ControllersInFront)
    std::array<ControllerHand, 2> hands{};
};

struct FrameOverlay {
    std::array<OverlayPixels, kOverlayImages> upload{};
    std::array<OverlayQuad, kOverlayQuads> quads{}; ///< drawn in this order, after the screen
    /// The game's screen goes in front of the head as it is now (Reset Position).
    bool recentre_screen = false;
    /// PSXR display: the screen's new place and size this frame (it stays there).
    ScreenMove screen_move;
    ControllerFrame controllers; ///< PSXR next-visuals
    bool menu_open = false; ///< the menu or PSXR's Window is up: the eyes aren't on the game
    ImmersiveWindow::EyesChange immersive; ///< Immersive's window and 3D Depth: for the core's eyes
};

/// PSXR display: the game's screen as the session showed it on the frame before (LOCAL), for the
/// beam and the grip. Not visible: no screen (no game, or a tracked frame or the Diorama, which
/// have no screen of their own to point at).
struct ScreenShown {
    bool visible = false;
    XrPosef pose{{0, 0, 0, 1}, {0, 0, 0}};
    float width_m = 0.0f, height_m = 0.0f;
    float curve_radius_m = 0.0f; ///< a cylinder's radius; 0 flat
    bool moved = false;          ///< a grip placed it (ScreenMove), not the settings
};

/// One frame's input.
struct FrameInput {
    const FrameXr::Input::InputFrame* input = nullptr;
    bool have_input = false; ///< synced this frame (the session is FOCUSED)
    std::string profile;     ///< the interaction profile's path, empty for none
    int64_t now_ns = 0;      ///< steady clock
    uint64_t frame = 0;      ///< XR frames since the session began
    /// Background Passthrough can show (PSXR android: Meta's, HTC's; PSXR next-picture: the alpha
    /// blend mode, SteamVR's on the Frame).
    bool passthrough_ok = false;
    /// PSXR display: the runtime's display period this frame (predictedDisplayPeriod), ns.
    int64_t display_period_ns = 0;
    /// PSXR display: the game's screen as shown on the frame before.
    ScreenShown screen;
    /// PSXR next-rows: the runtime has cylinder layers (Screen Curve can bend the screen).
    bool can_curve = true;
    /// PSXR next-rows: the Stats tab's Display (frames the runtime gave last second, < 0: none
    /// yet) and Late Frames (pacing's late pictures last second).
    double display_hz = -1.0;
    uint32_t late_frames = 0;
    /// PSXR display: where Reset Position left the screens' frame (LOCAL; yaw only): Azahar VR's
    /// LOCAL after its recenter, which its screen grab works in.
    XrPosef anchor{{0, 0, 0, 1}, {0, 0, 0}};
    /// PSXR display: the eyes (LOCAL space) and their fields of view on the frame before (Azahar
    /// VR's hud.cpp InView: a toast goes in the screen's corner only when both eyes see it).
    bool eyes_valid = false;
    XrView eyes[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    /// Half the width (tangent) of Immersive's picture on the frame before; 0: none was shown.
    float immersive_tan = 0.0f;
};

class FrameHooks {
public:
    virtual ~FrameHooks() = default;
    /// The XR thread, every frame between xrBeginFrame and xrEndFrame, before the screen's
    /// layers are put together. `out` starts empty every frame.
    virtual void OnFrame(const FrameInput& in, FrameOverlay* out) = 0;
};

} // namespace PSXR::VR
