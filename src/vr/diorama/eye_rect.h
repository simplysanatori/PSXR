// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: the part of an eye image the layers cover, without Vulkan (tests/pass_scale_test.cpp).
// The rest of it is clear, so only this part is drawn and handed to the runtime, with the field of
// view that belongs to it (XrCompositionLayerProjectionView::subImage and fov). The screen covers
// about a quarter of the Frame's eye.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "common/diorama_layers.h"

namespace PSXR::VR::Diorama {

struct EyeRect {
    uint32_t x = 0, y = 0, width = 0, height = 0;
};

/// `mvp`: the screen's local space to the eye's clip space (OpenGL's). `z_far`, `z_near`: the
/// farthest and nearest layer's z on the screen (metres, negative behind it), with what stands out
/// of them. `distance`: from the head, for the layers' window scale.
inline EyeRect CoveredRect(const std::array<float, 16>& mvp, float width, float height,
                           float curve_radius, float distance, float z_far, float z_near,
                           uint32_t eye_w, uint32_t eye_h) {
    const EyeRect whole{0, 0, eye_w, eye_h};
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (const float z : {z_far, 0.0f, z_near}) {
        const float window = std::clamp((distance - z) / std::max(distance, 0.05f), 0.25f, 4.0f);
        const float w = curve_radius > 0.0f ? width : width * window;
        for (int i = 0; i <= 16; i++) {
            const float u = static_cast<float>(i) / 8.0f - 1.0f;
            for (const float v : {-1.0f, 1.0f}) {
                const auto p = Common::Diorama::CurvedDioramaPoint(u, v, w, height * window,
                                                                   curve_radius, z);
                const auto row = [&](int r) {
                    return mvp[static_cast<std::size_t>(r)] * p[0] +
                           mvp[static_cast<std::size_t>(4 + r)] * p[1] +
                           mvp[static_cast<std::size_t>(8 + r)] * p[2] +
                           mvp[static_cast<std::size_t>(12 + r)];
                };
                const float cw = row(3);
                if (cw <= 0.05f) {
                    return whole; // beside or behind the eye
                }
                const float px = (row(0) / cw * 0.5f + 0.5f) * static_cast<float>(eye_w);
                const float py = (-row(1) / cw * 0.5f + 0.5f) * static_cast<float>(eye_h);
                x0 = std::min(x0, px);
                x1 = std::max(x1, px);
                y0 = std::min(y0, py);
                y1 = std::max(y1, py);
            }
        }
    }
    // A clear edge round it (the runtime's filter), in steps of 16.
    constexpr float kEdge = 8.0f;
    const auto down = [](float v, uint32_t hi) {
        return static_cast<uint32_t>(std::clamp(v - kEdge, 0.0f, static_cast<float>(hi))) & ~15u;
    };
    const auto up = [](float v, uint32_t hi) {
        return std::min((static_cast<uint32_t>(std::clamp(v + kEdge, 0.0f, static_cast<float>(hi))) + 15u) & ~15u, hi);
    };
    const uint32_t l = down(x0, eye_w), r = up(x1, eye_w), t = down(y0, eye_h), b = up(y1, eye_h);
    if (r <= l || b <= t) {
        return {0, 0, 16, 16}; // out of this eye's view: a clear corner
    }
    return {l, t, r - l, b - t};
}

/// The field of view of a part of an eye image. Angles as XrFovf's: left, right, up, down.
inline std::array<float, 4> RectFov(const std::array<float, 4>& fov, const EyeRect& r,
                                    uint32_t eye_w, uint32_t eye_h) {
    const float l = std::tan(fov[0]), w = std::tan(fov[1]) - l;
    const float u = std::tan(fov[2]), h = std::tan(fov[3]) - u;
    const auto x = [&](uint32_t px) {
        return std::atan(l + w * static_cast<float>(px) / static_cast<float>(eye_w));
    };
    const auto y = [&](uint32_t py) {
        return std::atan(u + h * static_cast<float>(py) / static_cast<float>(eye_h));
    };
    return {x(r.x), x(r.x + r.width), y(r.y), y(r.y + r.height)};
}

} // namespace PSXR::VR::Diorama
