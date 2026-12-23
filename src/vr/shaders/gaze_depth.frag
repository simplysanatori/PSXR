// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR: Eye-Tracked Convergence in Z-Buffer 3D, Azahar VR's convergence probe (vk_depth_shift.cpp
// PROBE_FRAG, c00087c07) into a 2x1 image. Pixel 0: the convergence depth of the 5x5 points of
// `conv` (round the gaze), as Azahar's. Pixel 1: that of `map`, the picture's middle, by the shift
// map's own numbers (depth_shift_map.frag), where it starts and comes back to.
// r: the depth (linear: the distance), g: 1 when there was something 3D.
#version 450 core
#extension GL_GOOGLE_include_directive : require

layout (location = 0) out vec2 result;
layout (set = 0, binding = 1) uniform sampler2D depth_tex;

#include "depth_shift_info.glsl"

vec2 Balanced(vec4 box, int count) {
    float total = 0.0, nearest = 0.0, n = 0.0;
    float lowest = 2.0, highest = -1.0;
    for (int j = 0; j < count; j++) {
        for (int i = 0; i < count; i++) {
            vec2 at = mix(box.xy, box.zw, vec2(float(i), float(j)) / float(count - 1));
            float d = texelFetch(depth_tex, Clamped(at), 0).r;
            if (abs(d - src.z) <= extra.x) {
                continue; // the sky, or where nothing 3D was drawn
            }
            float q = src.w > 0.5 ? d : 1.0 - d;
            float v = q;
            if (layer.w > 0.5) { // linear: 1 / the distance is what the shift goes by
                float u = 1.0 - q;
                if (u <= 1e-5) {
                    continue;
                }
                v = u;
                q = 1.0 / u;
            } else if (q >= 1.0 - extra.x) {
                continue; // a flat layer
            }
            lowest = min(lowest, v);
            highest = max(highest, v);
            total += q;
            nearest = max(nearest, q);
            n += 1.0;
        }
    }
    if (n < 0.5) {
        return vec2(0.0);
    }
    float mid = mix(total / n, nearest, 0.25);
    // Azahar's: one flat depth all over is a fade or a picture, not a scene (the middle: the map
    // takes it as it is)
    bool scene = count == 3 || highest - lowest > 1e-4;
    return vec2(layer.w > 0.5 ? clamp(1.0 / mid, 0.0, 1.0) : mid, scene ? 1.0 : 0.0);
}

void main() {
    result = gl_FragCoord.x < 1.0 ? Balanced(conv, 5) : Balanced(map, 3);
}
