// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
//
// PSXR super resolution: Azahar VR's Super Resolution shaders and size rule
// (vk_post_process.cpp, fix/super-res-stabilise 3bb6fc016). Ports of AMD FidelityFX CAS (MIT) and
// Qualcomm Snapdragon Game Super Resolution 1 (BSD-3-Clause); the SGSR 2 choice is Azahar's own
// after Qualcomm's SGSR 2 design. Notices: slang/LICENSES.txt.

#include "vr/post/super_res.h"

#include <algorithm>
#include <cmath>
#include <string_view>

#include "vr/post/post_shaders.h"

namespace PSXR::VR::Post {
namespace {

// AMD FidelityFX Contrast Adaptive Sharpening (CAS, MIT License). Azahar's builtin 8.
// 9-tap soft-min/soft-max local contrast adaptive sharpening & spatial upscaling.
constexpr std::string_view kFragAmdCas = R"(
void main() {
    vec2 src = max(pc.size_io.xy, vec2(1.0));
    vec2 inv = 1.0 / src;
    vec2 half_px = 0.5 * inv;
    vec2 lo = half_px;
    vec2 hi = vec2(1.0) - half_px;

    vec4 center = SampleColor(clamp(v_uv, lo, hi));
    vec3 c  = center.rgb;
    vec3 n  = SampleColor(clamp(v_uv + vec2( 0.0, -inv.y), lo, hi)).rgb;
    vec3 s  = SampleColor(clamp(v_uv + vec2( 0.0,  inv.y), lo, hi)).rgb;
    vec3 w  = SampleColor(clamp(v_uv + vec2(-inv.x,  0.0), lo, hi)).rgb;
    vec3 e  = SampleColor(clamp(v_uv + vec2( inv.x,  0.0), lo, hi)).rgb;
    vec3 nw = SampleColor(clamp(v_uv + vec2(-inv.x, -inv.y), lo, hi)).rgb;
    vec3 ne = SampleColor(clamp(v_uv + vec2( inv.x, -inv.y), lo, hi)).rgb;
    vec3 sw = SampleColor(clamp(v_uv + vec2(-inv.x,  inv.y), lo, hi)).rgb;
    vec3 se = SampleColor(clamp(v_uv + vec2( inv.x,  inv.y), lo, hi)).rgb;

    vec3 mn = min(min(min(n, s), min(e, w)), c);
    vec3 mn2 = min(mn, min(min(nw, ne), min(sw, se)));
    mn += mn2;

    vec3 mx = max(max(max(n, s), max(e, w)), c);
    vec3 mx2 = max(mx, max(max(nw, ne), max(sw, se)));
    mx += mx2;

    vec3 rcp_mx = 1.0 / max(mx, vec3(1e-5));
    vec3 amp = sqrt(clamp(min(mn, 2.0 - mx) * rcp_mx, 0.0, 1.0));
    float peak = -1.0 / mix(8.0, 5.0, clamp(pc.params.x, 0.0, 1.0));
    vec3 w_rgb = amp * peak;
    vec3 rcp_w = 1.0 / (1.0 + 4.0 * w_rgb);
    vec3 out_rgb = clamp((c + w_rgb * (n + s + e + w)) * rcp_w, 0.0, 1.0);
    fragColor = vec4(out_rgb * center.a, center.a);
}
)";

// Qualcomm Snapdragon Game Super Resolution 1.0 (SGSR 1, BSD-3-Clause). Azahar's builtin 9.
// Single-pass edge-directed Lanczos-2 spatial upscaling with anti-ringing and adaptive sharpening.
constexpr std::string_view kFragSgsr1 = R"(
float SgsrLuma(vec3 c) {
    return dot(c, vec3(0.299, 0.587, 0.114));
}

float FastLanczos2(float x) {
    float wa = x - 4.0;
    float wb = x * wa - wa;
    wa *= wa;
    return wb * wa;
}

void main() {
    vec2 src = max(pc.size_io.xy, vec2(1.0));
    vec2 inv = 1.0 / src;
    vec2 lo = 0.5 * inv;
    vec2 hi = vec2(1.0) - lo;

    vec2 grid = v_uv * src - 0.5;
    vec2 base_px = floor(grid);
    vec2 f = clamp(grid - base_px, 0.0, 1.0);
    vec2 uv00 = (base_px + 0.5) * inv;

    vec4 s00 = SampleColor(clamp(uv00, lo, hi));
    vec4 s10 = SampleColor(clamp(uv00 + vec2(inv.x, 0.0), lo, hi));
    vec4 s01 = SampleColor(clamp(uv00 + vec2(0.0, inv.y), lo, hi));
    vec4 s11 = SampleColor(clamp(uv00 + inv, lo, hi));

    // Outer cross neighbors for directional edge estimation and sharpening
    vec3 s_n = SampleColor(clamp(v_uv + vec2(0.0, -inv.y), lo, hi)).rgb;
    vec3 s_s = SampleColor(clamp(v_uv + vec2(0.0,  inv.y), lo, hi)).rgb;
    vec3 s_w = SampleColor(clamp(v_uv + vec2(-inv.x, 0.0), lo, hi)).rgb;
    vec3 s_e = SampleColor(clamp(v_uv + vec2( inv.x, 0.0), lo, hi)).rgb;

    float l00 = SgsrLuma(s00.rgb);
    float l10 = SgsrLuma(s10.rgb);
    float l01 = SgsrLuma(s01.rgb);
    float l11 = SgsrLuma(s11.rgb);

    // Local gradient direction (perpendicular to edge)
    float gx = (l10 - l00) + (l11 - l01);
    float gy = (l01 - l00) + (l11 - l10);
    float grad_len = length(vec2(gx, gy));
    float edge_factor = smoothstep(0.02, 0.16, grad_len);
    vec2 dir = grad_len > 1e-4 ? vec2(gx, gy) / grad_len : vec2(0.0);

    // Project sub-texel offsets along the gradient to preserve sharp diagonal edges
    vec2 d00 = vec2(0.0, 0.0) - f;
    vec2 d10 = vec2(1.0, 0.0) - f;
    vec2 d01 = vec2(0.0, 1.0) - f;
    vec2 d11 = vec2(1.0, 1.0) - f;

    // Anisotropic stretch: gentle narrowing across gradient so 2x2 Lanczos weights never collapse
    float aniso = mix(1.0, 1.32, edge_factor);
    vec2 tang = vec2(-dir.y, dir.x);
    vec2 p00 = vec2(dot(d00, dir) * aniso, dot(d00, tang));
    vec2 p10 = vec2(dot(d10, dir) * aniso, dot(d10, tang));
    vec2 p01 = vec2(dot(d01, dir) * aniso, dot(d01, tang));
    vec2 p11 = vec2(dot(d11, dir) * aniso, dot(d11, tang));

    // Smooth Lanczos2 lobe over normalized distance (clamped to [0, 0.99] so edges stay smooth)
    float w00 = max(FastLanczos2(clamp(dot(p00, p00) * 0.5, 0.0, 0.99)), 1e-4);
    float w10 = max(FastLanczos2(clamp(dot(p10, p10) * 0.5, 0.0, 0.99)), 1e-4);
    float w01 = max(FastLanczos2(clamp(dot(p01, p01) * 0.5, 0.0, 0.99)), 1e-4);
    float w11 = max(FastLanczos2(clamp(dot(p11, p11) * 0.5, 0.0, 0.99)), 1e-4);
    float wsum = w00 + w10 + w01 + w11;

    vec3 bil = mix(mix(s00.rgb, s10.rgb, f.x), mix(s01.rgb, s11.rgb, f.x), f.y);
    float out_a = mix(mix(s00.a, s10.a, f.x), mix(s01.a, s11.a, f.x), f.y);
    vec3 recon = (s00.rgb * w00 + s10.rgb * w10 + s01.rgb * w01 + s11.rgb * w11) / wsum;

    // Anti-ringing clamp to the 2x2 neighborhood
    vec3 mn_q = min(min(s00.rgb, s10.rgb), min(s01.rgb, s11.rgb));
    vec3 mx_q = max(max(s00.rgb, s10.rgb), max(s01.rgb, s11.rgb));
    recon = clamp(recon, mn_q, mx_q);

    // Contrast-adaptive luma-attenuated sharpening (avoids UI text halos and dark/bright clipping)
    float sharp = clamp(pc.params.x, 0.0, 1.0);
    vec3 avg_cross = 0.25 * (s_n + s_s + s_w + s_e);
    vec3 detail = recon - avg_cross;
    vec3 mn_all = min(mn_q, min(min(s_n, s_s), min(s_w, s_e)));
    vec3 mx_all = max(mx_q, max(max(s_n, s_s), max(s_w, s_e)));
    vec3 amp = sqrt(clamp(min(mn_all, 1.0 - mx_all) / max(mx_all, vec3(1e-4)), 0.0, 1.0));
    float gain = sharp * mix(0.25, 0.55, edge_factor);
    vec3 out_rgb = clamp(recon + detail * amp * gain, mn_all, mx_all);
    fragColor = vec4(out_rgb * out_a, out_a);
}
)";

// Qualcomm Snapdragon Game Super Resolution 2 (SGSR 2) inspired temporal GPU upscaler (BSD 3-Clause
// core math: 9-tap FastLanczos spatial reconstruction + YCoCg 3x3 variance clipping + local
// gradient optical-flow motion compensation + luma instability rejection + RCAS sharpening).
constexpr std::string_view kFragSgsr2 = R"(
#version 450 core
precision highp float;

layout(set = 0, binding = 0) uniform sampler2D u_tex;
layout(set = 0, binding = 1) uniform sampler2D u_hist;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColor;

layout(push_constant) uniform PC {
    vec4 size_io;   // xy: src size, zw: dst size
    vec4 size_base; // xy: native console pixel size, z: unused (cc_mode), w: has_history (0 or 1)
    vec4 params;    // x: sharpness (0..1), y: unused, z: preserve_alpha (0 or 1)
    vec4 uv_rect;   // xy: (left, top), zw: (right, bottom)
} pc;

// PSXR: uv_rect is in the image's pixels (as the curated shaders' SampleColor), and no Colour
// Correction.
vec4 SampleCurr(vec2 uv) {
    vec2 mapped = mix(pc.uv_rect.xy, pc.uv_rect.zw, clamp(uv, vec2(0.0), vec2(1.0))) /
                  vec2(textureSize(u_tex, 0));
    vec4 s = texture(u_tex, mapped);
    if (pc.params.z > 0.5) {
        vec3 rgb = s.a > 0.001 ? clamp(s.rgb / s.a, 0.0, 1.0) : vec3(0.0);
        return vec4(rgb, s.a);
    }
    return vec4(s.rgb, 1.0);
}

vec3 SampleHist(vec2 uv) {
    vec4 h = texture(u_hist, clamp(uv, vec2(0.0), vec2(1.0)));
    if (pc.params.z > 0.5) {
        return h.a > 0.001 ? clamp(h.rgb / h.a, 0.0, 1.0) : vec3(0.0);
    }
    return h.rgb;
}

vec3 RgbToYCoCg(vec3 c) {
    return vec3(
         0.25 * c.r + 0.5 * c.g + 0.25 * c.b,
         0.50 * c.r             - 0.50 * c.b,
        -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

vec3 YCoCgToRgb(vec3 ycc) {
    float t = ycc.x - ycc.z;
    return clamp(vec3(t + ycc.y, ycc.x + ycc.z, t - ycc.y), 0.0, 1.0);
}

// Fast approximate Lanczos-2 weight (SGSR 2 Pass 3 style)
float FastLanczos(float x2) {
    float a = clamp(1.0 - 0.25 * x2, 0.0, 1.0);
    float b = clamp(1.0 - 0.5625 * x2, 0.0, 1.0);
    return (25.0 / 16.0 * (0.4 * x2 - 1.0) * (0.4 * x2 - 1.0) - (25.0 / 16.0 - 1.0)) * a * a * b;
}

vec3 ClipYCoCgAABB(vec3 hist, vec3 mn, vec3 mx) {
    vec3 center = 0.5 * (mn + mx);
    vec3 extents = max(0.5 * (mx - mn), vec3(1e-4));
    vec3 offset = hist - center;
    vec3 unit = abs(offset / extents);
    float max_unit = max(unit.x, max(unit.y, unit.z));
    if (max_unit > 1.0) {
        return center + offset / max_unit;
    }
    return hist;
}

void main() {
    vec2 src_sz = max(pc.size_io.xy, vec2(1.0));
    vec2 dst_sz = max(pc.size_io.zw, vec2(1.0));
    vec2 inv_src = 1.0 / src_sz;
    vec2 inv_dst = 1.0 / dst_sz;

    // 1. 9-tap FastLanczos spatial reconstruction + YCoCg 3x3 variance statistics
    vec2 p = v_uv * src_sz - 0.5;
    vec2 base_p = floor(p);
    vec2 f = p - base_p;

    vec3 lanczos_sum = vec3(0.0);
    float weight_sum = 0.0;
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    vec3 mn_rgb = vec3(1.0);
    vec3 mx_rgb = vec3(0.0);
    vec3 c_center = vec3(0.0);
    float out_a = 1.0;

    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            vec2 off = vec2(float(dx), float(dy));
            vec2 sample_uv = (base_p + off + 0.5) * inv_src;
            vec4 sc = SampleCurr(sample_uv);
            vec3 rgb = sc.rgb;
            if (dx == 0 && dy == 0) {
                c_center = rgb;
                out_a = sc.a;
            }
            vec2 d = off - f;
            float w = max(FastLanczos(dot(d, d)), 0.0);
            lanczos_sum += rgb * w;
            weight_sum += w;

            vec3 ycc = RgbToYCoCg(rgb);
            m1 += ycc;
            m2 += ycc * ycc;
            mn_rgb = min(mn_rgb, rgb);
            mx_rgb = max(mx_rgb, rgb);
        }
    }
    vec3 spatial = weight_sum > 1e-4 ? clamp(lanczos_sum / weight_sum, mn_rgb, mx_rgb) : c_center;

    // 2. Temporal accumulation with local Lucas-Kanade sub-pixel flow + YCoCg variance clipping
    vec3 resolved = spatial;
    if (pc.size_base.w > 0.5) {
        vec3 mean_ycc = m1 / 9.0;
        vec3 var_ycc = max(m2 / 9.0 - mean_ycc * mean_ycc, vec3(0.0));
        vec3 sigma = sqrt(var_ycc);

        // Local high-res gradient on previous history for sub-pixel pan compensation
        vec3 h_c = SampleHist(v_uv);
        vec3 h_l = SampleHist(v_uv - vec2(inv_dst.x, 0.0));
        vec3 h_r = SampleHist(v_uv + vec2(inv_dst.x, 0.0));
        vec3 h_u = SampleHist(v_uv - vec2(0.0, inv_dst.y));
        vec3 h_d = SampleHist(v_uv + vec2(0.0, inv_dst.y));

        const vec3 kLuma = vec3(0.299, 0.587, 0.114);
        float y_curr = dot(spatial, kLuma);
        float y_hist = dot(h_c, kLuma);
        float gx = 0.5 * (dot(h_r, kLuma) - dot(h_l, kLuma));
        float gy = 0.5 * (dot(h_d, kLuma) - dot(h_u, kLuma));
        float dt = y_curr - y_hist;
        float denom = gx * gx + gy * gy + 0.018;
        vec2 mv_px = clamp((-dt / denom) * vec2(gx, gy), vec2(-1.5), vec2(1.5));
        vec2 hist_uv = v_uv + mv_px * inv_src;
        vec3 hist_rgb = SampleHist(hist_uv);

        // Luma instability & scene-cut detection: tightens clamp & rejects disoccluded history
        float luma_diff = abs(y_curr - dot(hist_rgb, kLuma));
        float luma_tol = max(sigma.x * 1.35, 0.035);
        float instability = clamp((luma_diff - luma_tol * 0.5) / max(luma_tol * 2.0, 0.04), 0.0, 1.0);
        float gamma = mix(1.15, 0.65, instability);

        vec3 hist_ycc = RgbToYCoCg(hist_rgb);
        vec3 clipped_ycc = ClipYCoCgAABB(hist_ycc, mean_ycc - gamma * sigma,
                                         mean_ycc + gamma * sigma);
        vec3 clipped_rgb = YCoCgToRgb(clipped_ycc);

        // High temporal lock on static/slow sub-pixel detail; rapid convergence on motion/cuts
        float hist_weight = mix(0.80, 0.08, instability);
        if (luma_diff > 0.35) {
            hist_weight = 0.0;
        }
        resolved = mix(spatial, clipped_rgb, hist_weight);
    }

    // 3. Contrast-adaptive edge sharpening (RCAS/SGSR-style, halo-clamped to local neighborhood)
    float sharp = clamp(pc.params.x, 0.0, 1.0);
    if (sharp > 0.005) {
        vec3 avg_rgb = YCoCgToRgb(m1 / 9.0);
        vec3 detail = resolved - avg_rgb;
        vec3 amp = sqrt(clamp(min(mn_rgb, 1.0 - mx_rgb) / max(mx_rgb, vec3(1e-4)), 0.0, 1.0));
        resolved = clamp(resolved + detail * amp * (sharp * 0.55), mn_rgb, mx_rgb);
    }
    fragColor = vec4(resolved * out_a, out_a);
}
)";

} // namespace

uint32_t SuperResScale(uint32_t res_scale, SuperResMode mode) {
    if (mode == SuperResMode::Off || res_scale == 0) {
        return res_scale;
    }
    switch (res_scale) {
    case 1:
        return 2;
    case 2:
        return 4;
    case 3:
        return 5;
    case 4:
    case 5:
        return 6;
    default:
        return res_scale;
    }
}

std::pair<uint32_t, uint32_t> SuperResOutputSize(uint32_t base_w, uint32_t base_h, uint32_t src_w,
                                                 uint32_t src_h, SuperResMode mode) {
    if (mode == SuperResMode::Off || src_w == 0 || src_h == 0) {
        return {src_w, src_h};
    }
    const uint32_t bw = base_w > 0 ? base_w : src_w;
    const uint32_t bh = base_h > 0 ? base_h : src_h;
    if (bw > 0 && bh > 0 && src_w % bw == 0 && src_h % bh == 0 && (src_w / bw) == (src_h / bh)) {
        const uint32_t out_scale = SuperResScale(src_w / bw, mode);
        return {bw * out_scale, bh * out_scale};
    }
    const bool low_res = src_w <= bw * 2u && src_h <= bh * 2u;
    const float mult = low_res ? 2.0f : 1.5f;
    uint32_t w = std::max(src_w, static_cast<uint32_t>(std::round(static_cast<float>(src_w) * mult)));
    uint32_t h = std::max(src_h, static_cast<uint32_t>(std::round(static_cast<float>(src_h) * mult)));
    const uint32_t cap_w = src_w >= src_h ? 2400u : 1440u;
    const uint32_t cap_h = src_w >= src_h ? 1440u : 2400u;
    if (w > cap_w || h > cap_h) {
        const float s = std::min(static_cast<float>(cap_w) / static_cast<float>(w),
                                 static_cast<float>(cap_h) / static_cast<float>(h));
        w = std::max(src_w, static_cast<uint32_t>(std::round(static_cast<float>(w) * s)));
        h = std::max(src_h, static_cast<uint32_t>(std::round(static_cast<float>(h) * s)));
    }
    return {w, h};
}

std::string SuperResFragSource(SuperResMode mode) {
    // CAS and SGSR 1 are curated-style passes: the curated shaders' header (one sampler, the push
    // block, SampleColor), then the pass's main. SGSR 2 has its own (the history sampler).
    std::string s{BuiltinFragHeader()};
    switch (mode) {
    case SuperResMode::AmdCas:
        return s += kFragAmdCas;
    case SuperResMode::Sgsr1:
        return s += kFragSgsr1;
    case SuperResMode::Sgsr2:
        return std::string{kFragSgsr2};
    case SuperResMode::Off:
        break;
    }
    return BuiltinFragSource(PostShaderId::Off);
}

const char* SuperResLabel(SuperResMode mode) {
    switch (mode) { // Azahar's kSuperRes
    case SuperResMode::Off:
        return "Off";
    case SuperResMode::AmdCas:
        return "AMD CAS";
    case SuperResMode::Sgsr1:
        return "SGSR 1";
    case SuperResMode::Sgsr2:
        return "SGSR 2";
    }
    return "Off";
}

} // namespace PSXR::VR::Post
