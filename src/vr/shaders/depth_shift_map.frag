// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR host3d: Azahar VR's shift map (vk_depth_shift.cpp MAP_FRAG, db2951904), one pass per frame
// at the source's pixels, shared by both eyes. r: the pixel's shift (2.0: a flat layer at the near
// plane, read as 0 and never spread), taken from a nearer neighbour within shift.x source pixels
// when that one is nearer by more than kEdgeJump (an edge): the game's outline and the edge's mixed
// pixels lie just outside the depth silhouette with the background's depth, and moved with the
// background they showed as a copy of the outline beside the object. g: 1 for a layer HUD Depth
// moves.
// Left out for PSXR: the 3DS's 2x vertical AA depth pairing and the layer test against the scene
// before its 2D layers (no such picture: a layer is what sits at the near plane, or, with layer.y,
// where the core left the clear depth).
#version 450 core
#extension GL_GOOGLE_include_directive : require

layout (location = 0) out vec4 color;
layout (set = 0, binding = 0) uniform sampler2D color_tex;
layout (set = 0, binding = 1) uniform sampler2D depth_tex;

#include "depth_shift_info.glsl"

float FetchDepth(vec2 p) {
    return texelFetch(depth_tex, Clamped(p), 0).r;
}

bool Clear(float d) {
    return abs(d - src.z) <= extra.x;
}

float Near(vec2 p) {
    float d = FetchDepth(p);
    if (Clear(d)) {
        return 0.0;
    }
    return src.w > 0.5 ? d : 1.0 - d;
}

float LinearDist(vec2 p) {
    float d = FetchDepth(p);
    if (Clear(d)) {
        return 0.0;
    }
    float u = src.w > 0.5 ? 1.0 - d : d;
    return u <= 1e-5 ? -1.0 : u;
}

// The shift, 2.0 for a flat layer at the near plane (FRAG's ShiftOf / ShiftOfW give it 0)
float RawShift(vec2 p, bool wbuf, float qc) {
    if (layer.y > 0.5 && Clear(FetchDepth(p))) {
        return 2.0; // PSXR: the core's clear depth is its 2D (nothing 3D drawn there)
    }
    if (wbuf) {
        float u = LinearDist(p);
        if (u < 0.0) {
            return 2.0;
        }
        if (u == 0.0) {
            return 1.0;
        }
        return qc > 0.0 ? clamp(1.0 - qc / u, -extra.y, 1.0) : 1.0;
    }
    float q = Near(p);
    if (q >= 1.0 - extra.x) {
        return 2.0;
    }
    return qc > 0.0 ? clamp(1.0 - q / qc, -extra.y, 1.0) : 1.0;
}

void main() {
    vec2 p = gl_FragCoord.xy;
    bool wbuf = layer.w > 0.5;
    float qc = extra.w;
    if (qc <= 0.0) { // no probe yet: FRAG's own convergence
        if (wbuf) {
            float sum_inv = 0.0;
            float max_inv = 0.0;
            float n = 0.0;
            for (int j = 0; j < 3; j++) {
                for (int i = 0; i < 3; i++) {
                    vec2 c = mix(conv.xy, conv.zw, vec2(float(i), float(j)) * 0.5);
                    if (layer.y > 0.5 && Clear(FetchDepth(c))) {
                        continue;
                    }
                    float u = LinearDist(c);
                    if (u > 1e-5) {
                        float inv_u = 1.0 / u;
                        sum_inv += inv_u;
                        max_inv = max(max_inv, inv_u);
                        n += 1.0;
                    }
                }
            }
            float mid_inv = n > 0.0 ? mix(sum_inv / n, max_inv, 0.25) : 0.0;
            qc = mid_inv > 0.0 ? clamp(1.0 / mid_inv, 0.0, 1.0) : 0.0;
        } else {
            float total = 0.0;
            float nearest = 0.0;
            float n = 0.0;
            for (int j = 0; j < 3; j++) {
                for (int i = 0; i < 3; i++) {
                    float q = Near(mix(conv.xy, conv.zw, vec2(float(i), float(j)) * 0.5));
                    if (q > 0.0 && q < 1.0 - extra.x) {
                        total += q;
                        nearest = max(nearest, q);
                        n += 1.0;
                    }
                }
            }
            qc = n > 0.0 ? mix(total / n, nearest, 0.25) : 0.0;
        }
    }
    float f = RawShift(p, wbuf, qc);
    if (f < 1.5 && shift.x > 0.5) {
        // An edge's rim rides with the nearer side: eight ways, three distances each
        const float kEdgeJump = 0.15;
        float best = f;
        for (int k = 1; k <= 3; k++) {
            float r = shift.x * float(k) / 3.0;
            float rd = r * 0.70710678;
            vec2 offs[8] = vec2[8](vec2(r, 0.0), vec2(-r, 0.0), vec2(0.0, r), vec2(0.0, -r),
                                   vec2(rd, rd), vec2(-rd, rd), vec2(rd, -rd), vec2(-rd, -rd));
            for (int i = 0; i < 8; i++) {
                float n = RawShift(p + offs[i], wbuf, qc);
                if (n < 1.5 && n < f - kEdgeJump) {
                    best = min(best, n);
                }
            }
        }
        f = best;
    }
    // g: a layer HUD Depth moves (at the near plane). PSXR: the core's clear depth taken as 2D
    // (layer.y) stays at the screen but isn't moved: it is also every 2D backdrop (PS1).
    bool sentinel = layer.y > 0.5 && Clear(FetchDepth(p));
    color = vec4(f, f > 1.5 && !sentinel ? 1.0 : 0.0, 0.0, 1.0);
}
