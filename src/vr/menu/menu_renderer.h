// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR menu-perf: the VR menu drawn on a thread of its own, as Azahar VR's in-game menu
// (frame_xr/menu_panel.cpp Worker): a drawing takes tens of milliseconds on the CPU, far more
// than a 120 Hz frame. The XR thread posts the MenuState it wants shown and takes the newest
// finished picture; it never waits for a drawing. Three canvases swap under a mutex held only
// for the swap: the worker draws into its own, a finished one waits in the middle, and the one
// the XR thread took stays its own (and its pixels valid) until it takes a newer one. A state
// posted while another is drawn replaces the one waiting: only the newest is drawn next.
//
// The draw function runs on the worker thread only, with the worker's own Kit (the glyph caches
// are not locked, md3.cpp): whatever it reads (covers, the pad's drawing) must be safe to read
// from there. Measuring text (Kit::TextWidth, SegmentEdges) stays fine on any thread.

#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

#include "vr/menu/md3.h"
#include "vr/menu/vr_menu.h"

namespace PSXR::VR::UI {

class MenuRenderer {
public:
    using DrawFn = std::function<void(FrameXr::Menu::Kit* kit, FrameXr::Menu::Canvas* canvas,
                                      const MenuState& state)>;

    /// Starts the worker. `width` x `height` pixels at `px_per_dp`.
    MenuRenderer(float px_per_dp, int width, int height, DrawFn draw);
    /// Waits for a drawing under way, then the worker ends.
    ~MenuRenderer();
    MenuRenderer(const MenuRenderer&) = delete;
    MenuRenderer& operator=(const MenuRenderer&) = delete;

    /// XR thread: draw this state next (instead of one posted and not begun). Its number.
    uint64_t Post(MenuState state);
    /// XR thread: the newest finished picture, if newer than the one taken last; it stays the XR
    /// thread's own until the next Take that returns one. Never waits for a drawing.
    const FrameXr::Menu::Canvas* Take();
    /// The number of the state the picture taken last shows (0: none yet).
    uint64_t Taken() const {
        return taken;
    }
    /// The picture taken last (empty before the first).
    const FrameXr::Menu::Canvas& Front() const {
        return front;
    }

    struct Stats {
        uint64_t draws = 0;
        double last_ms = 0.0, max_ms = 0.0;
    };
    Stats GetStats();

private:
    void Worker();

    float px_per_dp;
    DrawFn draw;
    std::mutex mutex;
    std::condition_variable cv;
    bool quit = false;
    // Posted, not begun.
    std::optional<MenuState> job;
    uint64_t job_seq = 0;
    // Finished, not taken.
    FrameXr::Menu::Canvas ready;
    uint64_t ready_seq = 0;
    bool has_ready = false;
    Stats stats;
    // The worker's.
    FrameXr::Menu::Canvas back;
    // The XR thread's.
    FrameXr::Menu::Canvas front;
    uint64_t posted = 0;
    uint64_t taken = 0;
    std::thread worker;
};

} // namespace PSXR::VR::UI
