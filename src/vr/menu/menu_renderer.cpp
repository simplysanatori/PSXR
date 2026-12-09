// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/menu/menu_renderer.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace PSXR::VR::UI {

MenuRenderer::MenuRenderer(float px_per_dp_, int width, int height, DrawFn draw_)
    : px_per_dp{px_per_dp_}, draw{std::move(draw_)} {
    back.Init(width, height);
    ready.Init(width, height);
    front.Init(width, height);
    worker = std::thread([this] { Worker(); });
}

MenuRenderer::~MenuRenderer() {
    {
        std::scoped_lock lock{mutex};
        quit = true;
    }
    cv.notify_all();
    worker.join();
}

uint64_t MenuRenderer::Post(MenuState state) {
    const uint64_t seq = ++posted;
    {
        std::scoped_lock lock{mutex};
        job = std::move(state); // the one waiting, if any, goes
        job_seq = seq;
    }
    cv.notify_one();
    return seq;
}

const FrameXr::Menu::Canvas* MenuRenderer::Take() {
    std::scoped_lock lock{mutex};
    if (!has_ready) {
        return nullptr;
    }
    std::swap(front.px, ready.px);
    taken = ready_seq;
    has_ready = false;
    return &front;
}

MenuRenderer::Stats MenuRenderer::GetStats() {
    std::scoped_lock lock{mutex};
    return stats;
}

void MenuRenderer::Worker() {
    FrameXr::Menu::Kit kit{px_per_dp}; // this thread's glyph caches
    while (true) {
        MenuState state;
        uint64_t seq = 0;
        {
            std::unique_lock lock{mutex};
            cv.wait(lock, [this] { return quit || job.has_value(); });
            if (quit) {
                return;
            }
            state = std::move(*job);
            job.reset();
            seq = job_seq;
        }
        const auto t0 = std::chrono::steady_clock::now();
        back.ResetClip();
        draw(&kit, &back, state);
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        std::scoped_lock lock{mutex};
        std::swap(back.px, ready.px); // a finished one not taken yet is drawn over
        ready_seq = seq;
        has_ready = true;
        stats.draws++;
        stats.last_ms = ms;
        stats.max_ms = std::max(stats.max_ms, ms);
    }
}

} // namespace PSXR::VR::UI
