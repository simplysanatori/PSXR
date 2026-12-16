// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: PNG files from a canvas or RGBA pixels, with zlib (the menu and pad dumps; the same writer
// as src/vr/host's).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "frame_xr/ui/ui_canvas.h"

namespace PSXR::VR::Png {

/// 8-bit RGBA (`alpha` false: RGB, alpha dropped), rows top down.
bool Write(const std::string& path, const std::vector<uint8_t>& rgba, unsigned w, unsigned h,
           bool alpha = false);
/// A canvas (premultiplied, R in the low byte): over its opaque backdrop as RGB, or with
/// `alpha`, un-premultiplied (Azahar VR's menu_dump WritePng).
bool Write(const std::string& path, const frame_xr::ui::Canvas& canvas, bool alpha = false);

} // namespace PSXR::VR::Png
