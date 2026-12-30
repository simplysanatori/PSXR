// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// pcsx2-qt's window for the Flat presenter (pcsx2-qt/PSXR/flat_window.h): every window system a
// desktop build has. 0.1.0 left Win32 out for PS2 games, and they ran without a picture.

#include <cstdio>

#include "pcsx2-qt/PSXR/flat_window.h"

int main() {
    using Window = PSXR::VR::Flat::Window;
    int failed = 0;
    const struct { WindowInfo::Type from; Window::Type to; const char* what; } cases[] = {
        {WindowInfo::Type::Win32, Window::Type::Win32, "Win32"},
        {WindowInfo::Type::X11, Window::Type::Xlib, "X11"},
        {WindowInfo::Type::Wayland, Window::Type::Wayland, "Wayland"},
        {WindowInfo::Type::Surfaceless, Window::Type::NoWindow, "no window"},
    };
    int display = 0, handle = 0;
    for (const auto& c : cases) {
        WindowInfo wi;
        wi.type = c.from;
        wi.display_connection = &display;
        wi.window_handle = &handle;
        wi.surface_width = 1280;
        wi.surface_height = 720;
        const Window w = FlatWindowOf(wi);
        const bool ok = w.type == c.to && w.display == &display && w.window == &handle && w.width == 1280 && w.height == 720;
        std::printf("%s: %s\n", ok ? "ok" : "FAILED", c.what);
        failed += ok ? 0 : 1;
    }
    return failed ? 1 : 0;
}
