// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR qt-cores: Flat, a core's picture in a desktop window. The same frame the headset gets
// (vr/core_frame.h: colour, optional depth, eye rectangles, stereo, aspect) goes through the same
// passes in the same order (vr/frame_passes.h: Z-Buffer 3D, Super Resolution, Shader) on the shared
// Vulkan device, then the screen pass (vr/screen_present.h) draws it into the window's swapchain
// with Flat 3D's layout: Off one eye, Side-by-Side (each eye at full width, the picture twice as
// wide), Half Side-by-Side (each eye squeezed into half), Swap Eyes. Letterboxed, black around.
//
// For any console: pcsx2-qt's PS1/PSP slot (pcsx2-qt/PSXR/PsxrCoreHost) calls Present from the
// libretro core's thread; the native PS2 can call it from the GS's frame sink. One thread presents;
// SetWindow and ClearWindow may come from another (the Qt thread) and wait for a present under way.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "vr/core_frame.h"
#include "vr/queue_lock.h"
#include "vr/settings_store.h"
#include "vr/stereo/depth_shift_pass.h"

namespace PSXR::VR::Flat {

/// A native window to draw into. The instance must have the window system's surface extension
/// (InstanceExtensions).
struct Window {
    enum class Type { NoWindow, Xlib, Wayland, Win32 };
    Type type = Type::NoWindow;
    void* display = nullptr;  ///< Xlib: Display*; Wayland: wl_display*; Win32: nothing
    void* window = nullptr;   ///< Xlib: the Window (an XID, as a pointer); Wayland: wl_surface*; Win32: HWND
    uint32_t width = 0, height = 0; ///< the size in pixels (Wayland has no other way to say it)
};

/// The surface extensions an instance needs for Window (VK_KHR_surface and the window systems').
std::vector<const char*> InstanceExtensions();

/// Flat 3D as the store has it (settings_keys.h kFlat3D, kFlatSwapEyes).
struct Layout {
    int flat_3d = 0;     ///< Keys::kFlat3DOff, kFlat3DSideBySide, kFlat3DHalfSideBySide
    bool swap_eyes = false;
};
/// The two eyes' regions of the window (0..1) for a picture of `aspect` (one eye's width over its
/// height) in a window `width` x `height`. `stereo` false or Flat 3D Off: one region, the left eye.
/// Returns how many regions are drawn (1 or 2).
int Regions(const Layout& layout, bool stereo, float aspect, uint32_t width, uint32_t height,
            float out[2][4]);

class FlatPresenter {
public:
    FlatPresenter();
    ~FlatPresenter();
    FlatPresenter(const FlatPresenter&) = delete;
    FlatPresenter& operator=(const FlatPresenter&) = delete;

    /// The passes and the screen pass on the shared device; `settings`: Flat 3D, the passes' rows.
    bool Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock,
              SettingsStore* settings);
    /// Waits for the GPU, then frees the swapchain, the surface and the passes.
    void Shutdown();

    /// A queue of the shared queue family for the window's presents only, and its lock (whoever
    /// waits for the whole device takes it too), before the first Present: a slow present then
    /// never holds the shared queue's lock. VK_NULL_HANDLE: the shared queue, under its lock.
    void SetPresentQueue(VkQueue queue, QueueLock* lock);
    /// The window to draw into from the next Present (any thread). Its size can change at any
    /// time: SetWindow again with the new size (Wayland), or the surface says (Xlib).
    void SetWindow(const Window& window);
    /// No window: waits for a Present under way, then frees the swapchain and the surface (before
    /// the window goes).
    void ClearWindow();

    /// Z-Buffer 3D's settings (vr/stereo/stereo_screen.h's sink), any thread.
    void SetZBuffer(const ZBufferSettings& settings);
    /// The running game's per-game key (its own values for the passes), any thread.
    void SetGame(const std::string& key);

    /// One frame of the core (the presenting thread): the passes, then the window, submitted on
    /// the shared queue after the frame's semaphores. One frame in flight, as the headset's
    /// (Runtime::SubmitFrame): the next Present waits for this one's GPU work; the core's next
    /// frame comes after it in the queue. The present itself runs on a thread of the presenter's:
    /// a frame that comes while one is still being presented is not drawn. False: nothing shown
    /// (no window, the swapchain could not be made, or a present under way).
    bool Present(const CoreFrame& frame);
    /// The window as the next Present draws it (Flat 3D's layout, letterboxed) to a PNG at `path`;
    /// `done` with the result, on the presenting thread. Any thread.
    void RequestScreenshot(const std::string& path, std::function<void(bool)> done = {});
    /// A core stopped (the presenting thread): the passes let go of its images.
    void CoreStopped();

    /// Pictures shown since Init (tests, logs).
    uint64_t Presented() const { return presented; }

private:
    bool PresentLocked(const CoreFrame& frame, bool* waited); ///< under the window's mutex
    struct Impl;
    std::unique_ptr<Impl> d;
    uint64_t presented = 0;
};

} // namespace PSXR::VR::Flat
