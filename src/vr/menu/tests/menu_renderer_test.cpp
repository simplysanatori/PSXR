// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// MenuRenderer: the worker's picture is the one VrMenu::Draw makes on the caller's thread, the
// newest posted state is the one shown, and posting and taking never wait for a drawing.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

#include "vr/menu/menu_renderer.h"

using namespace PSXR::VR::UI;
using Clock = std::chrono::steady_clock;

namespace {
int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                                  \
    do {                                                                                          \
        g_checks++;                                                                               \
        if (!(c)) {                                                                               \
            g_failed++;                                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                              \
        }                                                                                         \
    } while (0)

constexpr float kPx = 1.5f;
const int kW = static_cast<int>(std::lround(VrMenu::WIDTH * kPx));
const int kH = static_cast<int>(std::lround(VrMenu::HEIGHT * kPx));

void DrawMenu(FrameXr::Menu::Kit* kit, FrameXr::Menu::Canvas* canvas, const MenuState& state) {
    VrMenu::Draw(kit, canvas, state, [](const std::string&) { return nullptr; });
}

/// Takes until a picture for `seq` is in, at most `ms`.
const FrameXr::Menu::Canvas* WaitFor(MenuRenderer& r, uint64_t seq, int ms) {
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    while (Clock::now() < end) {
        r.Take();
        if (r.Taken() >= seq) {
            return &r.Front();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return nullptr;
}

double Ms(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

void SameAsDraw() {
    MenuRenderer r{kPx, kW, kH, DrawMenu};
    CHECK(r.Take() == nullptr);
    CHECK(r.Taken() == 0);
    for (MenuTab tab : {MenuTab::Main, MenuTab::Position, MenuTab::Settings}) {
        MenuState state;
        state.tab = tab;
        state.hover = MenuItem::Setting;
        const uint64_t seq = r.Post(state);
        const FrameXr::Menu::Canvas* got = WaitFor(r, seq, 5000);
        CHECK(got != nullptr);
        FrameXr::Menu::Kit kit{kPx};
        FrameXr::Menu::Canvas want;
        want.Init(kW, kH);
        DrawMenu(&kit, &want, state);
        CHECK(got && got->w == kW && got->h == kH && got->px == want.px);
    }
}

void NewestWins() {
    // A slow drawing that writes its state's tab into the first pixel.
    const auto slow = [](FrameXr::Menu::Kit*, FrameXr::Menu::Canvas* c, const MenuState& s) {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        c->px[0] = static_cast<uint32_t>(s.tab) + 1;
    };
    MenuRenderer r{kPx, 4, 4, slow};
    uint64_t last = 0;
    for (MenuTab tab : {MenuTab::Main, MenuTab::Games, MenuTab::Position, MenuTab::Controls,
                        MenuTab::Settings}) {
        MenuState s;
        s.tab = tab;
        const auto t0 = Clock::now();
        last = r.Post(s);
        r.Take();
        CHECK(Ms(t0) < 5.0); // a drawing is under way: no wait for it
    }
    const FrameXr::Menu::Canvas* got = WaitFor(r, last, 2000);
    CHECK(got != nullptr);
    CHECK(got && got->px[0] == static_cast<uint32_t>(MenuTab::Settings) + 1);
    // The first drawing, maybe the second, then the newest: never all five.
    CHECK(r.GetStats().draws < 5);
    // Nothing newer: nothing to take.
    CHECK(r.Take() == nullptr);
    CHECK(r.Taken() == last);
}

void TakenStaysOwn() {
    // The picture taken stays as it was while the worker draws the next ones.
    const auto fill = [](FrameXr::Menu::Kit*, FrameXr::Menu::Canvas* c, const MenuState& s) {
        std::fill(c->px.begin(), c->px.end(), static_cast<uint32_t>(s.tab) + 1);
    };
    MenuRenderer r{kPx, 4, 4, fill};
    MenuState s;
    s.tab = MenuTab::Games;
    const FrameXr::Menu::Canvas* got = WaitFor(r, r.Post(s), 2000);
    CHECK(got != nullptr);
    const std::vector<uint32_t> held = got ? got->px : std::vector<uint32_t>{};
    for (int i = 0; i < 20; i++) {
        s.tab = i % 2 ? MenuTab::Main : MenuTab::Controls;
        r.Post(s);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(got && got->px == held);
}
} // namespace

int main() {
    SameAsDraw();
    NewestWins();
    TakenStaysOwn();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
