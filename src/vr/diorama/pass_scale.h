// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: the resolution of LayerIntake's pass, without Vulkan (tests/pass_scale_test.cpp).
// A 2D game's art is the console's 320x224; at Internal Resolution 4x each of its pixels is a block
// of 4x4 equal ones, and the pass took sixteen times as long for the same picture (the Frame,
// 2026-12-22: 7 to 8.7 ms a picture). So: one pixel a block while every block is one colour, and
// more only while something finer is drawn (a texture filter, a pack, a sprite turned or scaled),
// and then no more than the eye images can show.

#pragma once

#include <algorithm>
#include <cstdint>

namespace PSXR::VR::Diorama {

/// The Internal Resolution a picture of this size was drawn at: `told` (what the core was last
/// told), if it fits the picture; 1 otherwise (the pass is as large as the picture). PS1 and PSP
/// draw 224 to 272 lines, PS1's and PS2's interlaced ones up to 512.
inline uint32_t PictureScale(uint32_t width, uint32_t height, uint32_t told) {
    if (told < 2 || width % told != 0 || height % told != 0) {
        return 1;
    }
    const uint32_t lines = height / told;
    return lines >= 200 && lines <= 576 ? told : 1;
}

/// What the pass draws at, times the console's resolution: a divisor of `factor`. `detail`:
/// something in the layers is finer than the console's pixels. `eye_pixels`: how wide the screen is
/// in an eye image (0: not known yet). `standalone`: a headset with a phone's GPU, where a layer
/// pixel may be up to two eye pixels wide from 2x on (Castlevania's clouds and water, polygons drawn
/// at 4x, kept the whole pass at 1024x896; at 1x the water is visibly coarser).
/// At 1x only where the one step above is a whole picture too large for it: PSP's 3x, 1440x810.
inline uint32_t PassScale(uint32_t factor, bool detail, uint32_t console_width, uint32_t eye_pixels,
                          bool standalone) {
    if (factor <= 1 || !detail) {
        return 1;
    }
    if (eye_pixels == 0 || console_width == 0) {
        return factor;
    }
    const bool from_one = factor % 2 != 0 && console_width * factor >= 1280;
    for (uint32_t n = 1; n < factor; n++) {
        // A fifth short of an eye pixel each doesn't show.
        if (factor % n == 0 && uint64_t{n} * console_width * (standalone && (n > 1 || from_one) ? 8 : 5) >= uint64_t{eye_pixels} * 4) {
            return n;
        }
    }
    return factor;
}

/// Whether the layers have detail, from the pass's own count of blocks of more than one colour.
/// On at once, off only after two seconds without any (a turned sprite comes and goes).
class DetailGate {
public:
    static constexpr uint32_t kBlocks = 16; ///< fewer: nothing anyone sees
    static constexpr uint32_t kHoldPasses = 120;
    void Note(uint32_t blocks) {
        if (blocks > kBlocks) {
            hold = kHoldPasses;
        } else if (hold > 0) {
            hold--;
        }
    }
    bool Detail() const {
        return hold > 0;
    }

private:
    uint32_t hold = 0;
};

} // namespace PSXR::VR::Diorama
