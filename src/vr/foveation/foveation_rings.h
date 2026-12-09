// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR foveation: ported from Azahar VR src/video_core/renderer_vulkan/vk_foveation.h (sr-fix).
// Kept: the levels, the presets, Low's own rings, the rate bytes, the ring maths and the rate
// image. Changed (owner, 2026-12-09): no eye tracking no longer means Off; foveation runs wherever
// the GPU has variable-rate shading, fixed and sharp in the centre without a gaze. Left out: the
// fragment density map parts (QCOM offsets, density bytes; PSXR uses only the shading rate
// attachment) and IsEyePicture (the 3DS top screen's sizes; each core finds its own picture).
// Added: two centres in one rate image (a PS2 target that packs both eyes side by side).

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <vector>

namespace PSXR::VR::Foveation {

/// The test switch: PSXR_FOVEATION=0..3 overrides the menu's level (Off, Low, Medium, High).
inline constexpr const char* kSwitch = "PSXR_FOVEATION";

/// 0 (off, also for anything else), 1 (Low), 2 (Medium), or 3 (High).
inline int LevelFromText(const char* text) {
    if (!text || !*text) {
        return 0;
    }
    const long v = std::strtol(text, nullptr, 10);
    return v >= 3 ? 3 : (v == 2 ? 2 : (v == 1 ? 1 : 0));
}

/// The test switch's level when PSXR_FOVEATION is set and non-empty.
inline std::optional<int> EnvOverride() {
    const char* env = std::getenv(kSwitch);
    if (!env || !*env) {
        return std::nullopt;
    }
    return LevelFromText(env);
}

/// A texel of the shading rate image: log2(width) << 2 | log2(height) of the fragment size.
inline constexpr std::uint8_t kRate1x1 = 0;
inline constexpr std::uint8_t kRate1x2 = (0 << 2) | 1;
inline constexpr std::uint8_t kRate2x2 = (1 << 2) | 1;
inline constexpr std::uint8_t kRate2x4 = (1 << 2) | 2;
inline constexpr std::uint8_t kRate4x4 = (2 << 2) | 2;

inline constexpr std::uint32_t kMinInnerPct = 10;
inline constexpr std::uint32_t kMaxInnerPct = 80;
inline constexpr std::uint32_t kMinMiddlePct = 20;
inline constexpr std::uint32_t kMaxMiddlePct = 100;
inline constexpr std::uint32_t kMaxRateIndex = 4;

/// Shading rate byte for a menu rate index: 0=1x1, 1=1x2, 2=2x2, 3=2x4, 4=4x4.
inline constexpr std::uint8_t RateByte(std::uint32_t index) {
    switch (index) {
    case 0:
        return kRate1x1;
    case 1:
        return kRate1x2;
    case 2:
        return kRate2x2;
    case 3:
        return kRate2x4;
    default:
        return kRate4x4;
    }
}

/// Complete foveation parameters for the three concentric rings around the gaze point.
struct Params {
    int level = 0; ///< 0 = Off, 1 = Low, 2 = Medium, 3 = High
    std::uint32_t inner_pct = 40;
    std::uint32_t middle_pct = 70;
    std::uint32_t middle_rate = 2; ///< 0=Full (1x1), 1=1/2 (1x2), 2=1/4 (2x2), 3=1/8 (2x4), 4=1/16 (4x4)
    std::uint32_t outer_rate = 4;
    bool operator==(const Params&) const = default;
};

/// Preset parameters for VR menu notches:
/// 1 = Low (55%/85%, 1/2 & 1/4), 2 = Medium (40%/70%, 1/4 & 1/16), 3 = High (20%/45%, 1/4 & 1/16).
inline constexpr Params PresetParams(int level) {
    if (level <= 0) {
        return Params{0, 40, 70, 2, 4};
    }
    if (level == 1) {
        return Params{1, 55, 85, 1, 2};
    }
    if (level == 2) {
        return Params{2, 40, 70, 2, 4};
    }
    return Params{3, 20, 45, 2, 4};
}

/// Low's own rings for a Low that has Medium's (the settings' defaults), else nothing.
inline std::optional<Params> LowRings(std::uint32_t level, std::uint32_t inner_pct,
                                      std::uint32_t middle_pct, std::uint32_t middle_rate,
                                      std::uint32_t outer_rate) {
    const Params medium = PresetParams(2);
    if (level != 1 || inner_pct != medium.inner_pct || middle_pct != medium.middle_pct ||
        middle_rate != medium.middle_rate || outer_rate != medium.outer_rate) {
        return std::nullopt;
    }
    return PresetParams(1);
}

/// Parameters for a test-switch override (PSXR_FOVEATION=0..3).
inline constexpr Params EnvParams(int env_level) {
    return PresetParams(env_level);
}

/// Effective foveation parameters: PSXR_FOVEATION overrides if set; otherwise the menu's, only
/// where the GPU (and the core) can foveate. Azahar's took the menu's only with eye tracking; PSXR
/// foveates without it too, sharp in the centre (owner, 2026-12-09).
inline Params EffectiveParams(std::uint32_t setting_level, bool can_foveate,
                              std::uint32_t inner_pct, std::uint32_t middle_pct,
                              std::uint32_t middle_rate, std::uint32_t outer_rate) {
    if (!can_foveate) {
        return Params{0, 40, 70, 2, 4};
    }
    if (const auto env = EnvOverride(); env.has_value()) {
        return EnvParams(*env);
    }
    if (setting_level == 0) {
        return Params{0, 40, 70, 2, 4};
    }
    if (const auto low = LowRings(setting_level, inner_pct, middle_pct, middle_rate, outer_rate)) {
        return *low;
    }
    return Params{
        static_cast<int>(std::min<std::uint32_t>(setting_level, 3u)),
        std::clamp(inner_pct, kMinInnerPct, kMaxInnerPct),
        std::clamp(middle_pct, kMinMiddlePct, kMaxMiddlePct),
        std::min(middle_rate, kMaxRateIndex),
        std::min(outer_rate, kMaxRateIndex),
    };
}

/// Shading rate for a normalised ellipse distance `d` from the fovea centre.
inline std::uint8_t RateForDistance(const Params& p, float d) {
    if (p.level <= 0) {
        return kRate1x1;
    }
    const float inner = static_cast<float>(p.inner_pct) * 0.01f;
    const float middle = std::max(inner, static_cast<float>(p.middle_pct) * 0.01f);
    if (d <= inner) {
        return kRate1x1;
    }
    if (d <= middle) {
        return RateByte(p.middle_rate);
    }
    return RateByte(p.outer_rate);
}

inline std::uint8_t RateForDistance(int level, float d) {
    return RateForDistance(EnvParams(level), d);
}

/// The rate of the texel at (x, y) of a w x h image. The centre of the full rate is at
/// (centre_x, centre_y) of the picture; the rings are ellipses of the picture (radius 1 = half its
/// width/height).
inline std::uint8_t RateAt(const Params& p, std::uint32_t x, std::uint32_t y, std::uint32_t w,
                           std::uint32_t h, float centre_y = 0.5f, float centre_x = 0.5f) {
    if (p.level <= 0) {
        return kRate1x1;
    }
    const float dx = ((static_cast<float>(x) + 0.5f) / static_cast<float>(w) - centre_x) * 2.0f;
    const float dy =
        ((static_cast<float>(y) + 0.5f) / static_cast<float>(h) - centre_y) * 2.0f;
    return RateForDistance(p, std::sqrt(dx * dx + dy * dy));
}

inline std::uint8_t RateAt(int level, std::uint32_t x, std::uint32_t y, std::uint32_t w,
                           std::uint32_t h, float centre_y = 0.5f, float centre_x = 0.5f) {
    return RateAt(EnvParams(level), x, y, w, h, centre_y, centre_x);
}

/// The rate image for a picture of width x height pixels with square texels of `texel` pixels.
/// When the active eye picture occupies a sub-rectangle `(rect_x, rect_y, rect_w, rect_h)` inside
/// a padded surface (e.g. 240 x 400 inside 256 x 512), the foveal ellipses are centred and scaled
/// to that sub-rectangle instead of the full padded surface.
inline std::vector<std::uint8_t> MakeRateImage(const Params& p, std::uint32_t width,
                                               std::uint32_t height, std::uint32_t texel,
                                               float centre_y = 0.5f, float centre_x = 0.5f,
                                               std::uint32_t rect_x = 0, std::uint32_t rect_y = 0,
                                               std::uint32_t rect_w = 0,
                                               std::uint32_t rect_h = 0) {
    const std::uint32_t w = (width + texel - 1) / texel;
    const std::uint32_t h = (height + texel - 1) / texel;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * h);
    const bool subrect = rect_w > 0 && rect_h > 0 &&
                         (rect_x != 0 || rect_y != 0 || rect_w != width || rect_h != height);
    if (!subrect) {
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                out[static_cast<std::size_t>(y) * w + x] =
                    RateAt(p, x, y, w, h, centre_y, centre_x);
            }
        }
        return out;
    }
    const float rw = static_cast<float>(rect_w);
    const float rh = static_cast<float>(rect_h);
    const float rx = static_cast<float>(rect_x);
    const float ry = static_cast<float>(rect_y);
    const float t = static_cast<float>(texel);
    for (std::uint32_t y = 0; y < h; ++y) {
        const float py = (static_cast<float>(y) + 0.5f) * t;
        const float dy = ((py - ry) / rh - centre_y) * 2.0f;
        for (std::uint32_t x = 0; x < w; ++x) {
            if (p.level <= 0) {
                out[static_cast<std::size_t>(y) * w + x] = kRate1x1;
                continue;
            }
            const float px = (static_cast<float>(x) + 0.5f) * t;
            const float dx = ((px - rx) / rw - centre_x) * 2.0f;
            const float d = std::sqrt(dx * dx + dy * dy);
            out[static_cast<std::size_t>(y) * w + x] = RateForDistance(p, d);
        }
    }
    return out;
}

inline std::vector<std::uint8_t> MakeRateImage(int level, std::uint32_t width,
                                               std::uint32_t height, std::uint32_t texel,
                                               float centre_y = 0.5f, float centre_x = 0.5f,
                                               std::uint32_t rect_x = 0, std::uint32_t rect_y = 0,
                                               std::uint32_t rect_w = 0,
                                               std::uint32_t rect_h = 0) {
    return MakeRateImage(EnvParams(level), width, height, texel, centre_y, centre_x, rect_x, rect_y,
                         rect_w, rect_h);
}

/// PSXR: an eye's picture inside a render target (pixels) and where its full rate is (0..1 of the
/// picture, v down).
struct EyeArea {
    float x = 0, y = 0, w = 0, h = 0;
    float u = 0.5f, v = 0.5f;
};

/// PSXR: the rate image of a target that holds one or two eyes' pictures (a PS2 target packing
/// both eyes side by side): each texel takes the finer rate of the eyes' rings. `count` 0: all
/// full rate.
inline std::vector<std::uint8_t> MakeRateImageEyes(const Params& p, std::uint32_t width,
                                                   std::uint32_t height, std::uint32_t texel,
                                                   const EyeArea* eyes, int count) {
    const std::uint32_t w = (width + texel - 1) / texel;
    const std::uint32_t h = (height + texel - 1) / texel;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * h, kRate1x1);
    if (p.level <= 0 || count <= 0) {
        return out;
    }
    const float t = static_cast<float>(texel);
    for (std::uint32_t y = 0; y < h; ++y) {
        const float py = (static_cast<float>(y) + 0.5f) * t;
        for (std::uint32_t x = 0; x < w; ++x) {
            const float px = (static_cast<float>(x) + 0.5f) * t;
            float d = 1e9f;
            for (int e = 0; e < count; e++) {
                const EyeArea& a = eyes[e];
                if (a.w <= 0.0f || a.h <= 0.0f) {
                    continue;
                }
                const float dx = ((px - a.x) / a.w - a.u) * 2.0f;
                const float dy = ((py - a.y) / a.h - a.v) * 2.0f;
                d = std::min(d, std::sqrt(dx * dx + dy * dy));
            }
            out[static_cast<std::size_t>(y) * w + x] = RateForDistance(p, d);
        }
    }
    return out;
}

} // namespace PSXR::VR::Foveation
