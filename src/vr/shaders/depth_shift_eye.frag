// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR host3d: Azahar VR's Depth Shift eye pass over the shift map (vk_depth_shift.cpp
// MAPPED_FRAG, db2951904): FRAG's front-to-back coarse-to-fine parallax search with one map fetch
// per sample, the layers from the map. PSXR: the picture is normalised by its own size (a libretro
// frame is the top-left part of its image), Convergence moves the whole eye (more.w), the hole's
// pixel scale is the console's (more.x), and with no scene-before-layers picture a layer pixel
// is drawn from the picture itself.
#version 450 core
#extension GL_GOOGLE_include_directive : require

layout (location = 0) out vec4 color;
layout (set = 0, binding = 0) uniform sampler2D color_tex;
layout (set = 0, binding = 1) uniform sampler2D map_tex;

#include "depth_shift_info.glsl"

vec2 MapAt(vec2 p) {
    return texelFetch(map_tex, Clamped(p), 0).rg;
}

float SampleShift(vec2 p) {
    float f = MapAt(p).r;
    return f > 1.5 ? 0.0 : f; // a flat layer: at the screen
}

bool IsLayer(vec2 p) {
    return MapAt(p).g > 0.5;
}

vec2 ClampAlong(vec2 p, vec2 dir) {
    float a = clamp(dot(p, dir), shift.z, shift.w);
    return p + dir * (a - dot(p, dir));
}

vec4 Picture(vec2 p) {
    return texture(color_tex, p / vec2(textureSize(color_tex, 0)));
}

void main() {
    vec2 o = gl_FragCoord.xy;
    vec2 dir = shift.y > 0.5 ? vec2(0.0, 1.0) : vec2(1.0, 0.0);
    vec2 s = vec2(map.x + map.y * o.x, map.z + map.w * o.y) - dir * more.w;
    // A 2D layer over the scene: at the screen, or moved by HUD Depth (layer.z, this eye)
    vec2 h = ClampAlong(s - dir * layer.z, dir);
    if (IsLayer(h)) {
        color = Picture(h);
        return;
    }
    if (abs(shift.x) <= 1e-4 && extra.z <= 0.5) {
        color = Picture(ClampAlong(s, dir));
        return;
    }
    vec2 p = ClampAlong(s, dir);
    if (abs(shift.x) > 1e-4) {
        const float t_min = -extra.y;
        const float t_max = 1.0;
        const int kSteps = clamp(int(ceil(abs(shift.x) * (t_max - t_min) * 0.5)), 12, 28);
        const float dt = (t_max - t_min) / float(kSteps);
        const float kJumpThresh = 0.08;
        float prev_t = t_min;
        vec2 prev_p = ClampAlong(s - dir * (shift.x * prev_t), dir);
        float prev_sh = SampleShift(prev_p);
        float prev_err = prev_sh - prev_t;
        bool found = false;
        for (int i = 1; i <= kSteps; i++) {
            float cur_t = t_min + dt * float(i);
            vec2 cur_p = ClampAlong(s - dir * (shift.x * cur_t), dir);
            float cur_sh = SampleShift(cur_p);
            float cur_err = cur_sh - cur_t;
            if (prev_err >= 0.0 && cur_err <= 0.0) {
                float lo_t = prev_t, hi_t = cur_t;
                vec2 lo_p = prev_p, hi_p = cur_p;
                float lo_sh = prev_sh, hi_sh = cur_sh;
                float lo_err = prev_err, hi_err = cur_err;
                for (int r = 0; r < 3; r++) {
                    float mid_t = 0.5 * (lo_t + hi_t);
                    vec2 mid_p = ClampAlong(s - dir * (shift.x * mid_t), dir);
                    float mid_sh = SampleShift(mid_p);
                    float mid_err = mid_sh - mid_t;
                    if (mid_err >= 0.0) {
                        lo_t = mid_t; lo_p = mid_p; lo_sh = mid_sh; lo_err = mid_err;
                    } else {
                        hi_t = mid_t; hi_p = mid_p; hi_sh = mid_sh; hi_err = mid_err;
                    }
                }
                if (abs(hi_sh - lo_sh) > kJumpThresh) {
                    float bg_sh = max(lo_sh, hi_sh);
                    vec2 bg_p = ClampAlong(s - dir * (shift.x * bg_sh), dir);
                    float bg_check = SampleShift(bg_p);
                    if (bg_check >= bg_sh - kJumpThresh) {
                        p = bg_p;
                    } else {
                        // A hole: the background mirrored about the edge (FRAG). The map's edge
                        // already lies past the object's rim, so the mirror reads clean background.
                        vec2 edge_p = lo_sh > hi_sh ? lo_p : hi_p;
                        float bg_dir = (lo_sh > hi_sh) ? (lo_t - hi_t) : (hi_t - lo_t);
                        float away = sign(shift.x * bg_dir);
                        float px = more.x;
                        float depth_in = min(abs(dot(bg_p - edge_p, dir)), 48.0 * px);
                        vec2 mirrored = ClampAlong(edge_p - dir * (away * (depth_in + 1.0 * px)), dir);
                        vec2 nudged = ClampAlong(edge_p - dir * (away * 2.0 * px), dir);
                        if (SampleShift(mirrored) >= bg_sh - kJumpThresh) {
                            p = mirrored;
                        } else {
                            p = (SampleShift(nudged) >= bg_sh - kJumpThresh) ? nudged : edge_p;
                        }
                    }
                } else {
                    float denom = lo_err - hi_err;
                    float frac = denom > 1e-5 ? clamp(lo_err / denom, 0.0, 1.0) : 0.5;
                    float hit_t = mix(lo_t, hi_t, frac);
                    p = ClampAlong(s - dir * (shift.x * hit_t), dir);
                }
                found = true;
                break;
            }
            prev_t = cur_t;
            prev_p = cur_p;
            prev_sh = cur_sh;
            prev_err = cur_err;
        }
        if (!found) {
            float max_sh = -2.0;
            for (int i = 0; i <= 4; i++) {
                float t = mix(t_min, t_max, float(i) * 0.25);
                vec2 q = ClampAlong(s - dir * (shift.x * t), dir);
                float sh = SampleShift(q);
                if (sh >= max_sh) {
                    max_sh = sh;
                    p = q;
                }
            }
        }
    }
    color = Picture(p);
    if (extra.z > 0.5) { // PSXR_DEPTH_SHIFT_VIEW=1: the shift (grey, mid none), red flat/sky
        float f0 = MapAt(s).r;
        color = f0 < 0.999 ? vec4(vec3(f0 * 0.4 + 0.5), 1.0) : vec4(1.0, 0.0, 0.0, 1.0);
        color.g = MapAt(s).g > 0.5 ? 1.0 : color.g; // layers green
    }
}
