// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR display: what Azahar VR's frame_xr.h and overlays.h give the window's panel and the
// headset keyboard (qt_mirror/mirror_panel, keyboard/keyboard_panel, copied as they are), on
// PSXR's overlay seam (frame_hooks.h): an OverlayChain is one of the session's overlay images, an
// upload is that image's OverlayPixels for this frame, and a Quad goes out as an OverlayQuad of
// the slot the shell gives it. The session makes the swapchains (vr/overlay_images.h).

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "vr/frame_hooks.h"
#include "vr/xr_includes.h"

namespace FrameXr {

/// The frame, as far as the panels look at it.
struct FrameInfo {
    XrTime display_time = 0;
    XrDuration display_period = 0;
    bool should_render = true;
};

/// A quad layer (Azahar's frame_xr.h Quad); `swapchain` names an overlay image (ChainImage).
struct Quad {
    XrSwapchain swapchain = XR_NULL_HANDLE;
    XrRect2Di image_rect{};
    XrPosef pose{{0, 0, 0, 1}, {0, 0, 0}};
    XrExtent2Df size{1.0f, 1.0f};
    XrEyeVisibility eye = XR_EYE_VISIBILITY_BOTH;
    XrCompositionLayerFlags flags = 0;
    int order = 0;
    bool visible = true;
    bool with_game = true;
};

/// Azahar's OverlayChain: here one of the session's overlay images. `image` is set where the
/// chain is declared.
struct OverlayChain {
    PSXR::VR::OverlayImage image = PSXR::VR::OverlayImage::Window;
    XrSwapchain handle = XR_NULL_HANDLE; ///< a token naming `image` once made (ChainImage)
    uint32_t width = 0;
    uint32_t height = 0;
    bool has_image = false; ///< uploaded once: may be shown
};

/// The overlay image a Quad's swapchain names, or false for none.
inline bool ChainImage(XrSwapchain handle, PSXR::VR::OverlayImage* image) {
    const auto v = reinterpret_cast<uintptr_t>(handle);
    if (v == 0 || v > static_cast<uintptr_t>(PSXR::VR::kOverlayImages)) {
        return false;
    }
    *image = static_cast<PSXR::VR::OverlayImage>(v - 1);
    return true;
}

/// Azahar's OverlayUploader on FrameOverlay::upload. The XR thread; SetFrame each frame first.
class OverlayUploader {
public:
    void SetFrame(PSXR::VR::FrameOverlay* frame) {
        out = frame;
    }
    bool CreateChain(XrSession, VkFormat, uint32_t width, uint32_t height, OverlayChain& chain) {
        chain.handle =
            reinterpret_cast<XrSwapchain>(static_cast<uintptr_t>(chain.image) + 1); // ChainImage
        chain.width = width;
        chain.height = height;
        chain.has_image = false;
        if (out) {
            PSXR::VR::OverlayPixels& px = out->upload[static_cast<int>(chain.image)];
            px.width = width;
            px.height = height;
            px.prepare = true;
        }
        return true;
    }
    void DestroyChain(OverlayChain& chain) {
        chain.handle = XR_NULL_HANDLE;
        chain.width = chain.height = 0;
        chain.has_image = false;
    }
    /// `rgba` (premultiplied, R first) goes to the session after the shell's OnFrame. A small
    /// picture is copied here (the keyboard's ring and pill are made on the stack); a large one
    /// (the window, the keys) is not: its owner keeps it to the next frame, as the panels do.
    bool Upload(OverlayChain& chain, const uint8_t* rgba) {
        if (!out || !chain.handle || !rgba) {
            return false;
        }
        const size_t bytes = size_t{chain.width} * chain.height * 4;
        const uint32_t* pixels = reinterpret_cast<const uint32_t*>(rgba);
        if (bytes <= kCopyBytes) {
            auto& copy = copies[static_cast<size_t>(chain.image)];
            copy.assign(pixels, pixels + bytes / 4);
            pixels = copy.data();
        }
        PSXR::VR::OverlayPixels& px = out->upload[static_cast<int>(chain.image)];
        px.pixels = pixels;
        px.width = chain.width;
        px.height = chain.height;
        px.prepare = false;
        chain.has_image = true;
        return true;
    }

private:
    static constexpr size_t kCopyBytes = 512 * 1024;
    PSXR::VR::FrameOverlay* out = nullptr;
    std::array<std::vector<uint32_t>, PSXR::VR::kOverlayImages> copies;
};

// ---- Azahar's frame_xr.h: the window's panel (the Qt side's FrameMirror talks to these) ----

struct HomePanelImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
    /// How much wider the panel is than the width it was placed with (1 = as placed): a window
    /// shown larger, or a dialog that does not fit it, gets a larger panel (>= 1).
    float panel_scale = 1.0f;
};

/// What the controllers did on the home panel. u, v: 0..1 across the image (v down).
struct HomePanelEvent {
    /// AzaharFrame gamelist: ListStep moves the game list's highlight `step` games (-1 up, +1
    /// down), ListStart starts the highlighted game (input/list_nav.h).
    enum class Type : uint8_t { Move, Leave, Press, Release, Wheel, Escape, ListStep, ListStart };
    enum class Button : uint8_t { Left, Right };
    Type type = Type::Move;
    Button button = Button::Left;
    float u = 0.0f;
    float v = 0.0f;
    float wheel = 0.0f; ///< Wheel: notches, positive scrolls up
    int step = 0;       ///< ListStep
};

/// Non-empty: the window's panel shows while no game runs (and when the VR menu asks for
/// PSXR's Window), and `on_event` gets its input (called on the XR thread: queue to the GUI
/// thread). Empty: no panel. Any thread. (vr/qt_mirror/window_panel.cpp)
void SetHomePanel(std::function<void(const HomePanelEvent&)> on_event);
/// The home panel's newest image (any thread). Shown from the next frame on.
void SetHomePanelImage(std::shared_ptr<const HomePanelImage> image);
/// AzaharFrame gamelist: whether the controllers drive the game list now. Any thread.
void SetHomePanelListNav(bool enabled);
/// AzaharFrame tabmenu: while the in-game menu is open, show PSXR's window (true) or the menu.
void SetInGameMenuWindow(bool window);

} // namespace FrameXr
