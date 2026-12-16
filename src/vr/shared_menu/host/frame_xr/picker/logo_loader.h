// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: PSXR's own frame_xr/picker/logo_loader.h for the shared files (src/vr_shared): Azahar VR's
// FindArtFile looks in its art folder (its picker's logo and fonts); PSXR has none. The stats
// panel (vis/panel_art.cpp) asks it for Noto Sans first and then looks in the Linux
// distributions' font folders itself; on Android, Noto Sans is in /system/fonts when the system
// has it (as the headset keyboard looks, vr/keyboard/art.cpp).

#pragma once

#include <fstream>
#include <string>

namespace frame_xr::picker {

/// The file `name` (NotoSans-Regular.ttf, NotoSans-Bold.ttf) where PSXR finds it, else empty.
inline std::string FindArtFile(const std::string& name) {
#if defined(__ANDROID__)
    const std::string path = "/system/fonts/" + name;
    if (std::ifstream(path).good()) {
        return path;
    }
#else
    static_cast<void>(name);
#endif
    return {};
}

} // namespace frame_xr::picker
