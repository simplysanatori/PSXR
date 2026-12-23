// Copyright 2026 PSXR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR: Eye-Tracked Convergence in Geometry 3D: how far apart the two eyes' pictures of what is
// looked at are. The cores draw the eyes and hand over no depth. Each pixel of the kMatchSteps x 1
// image is one distance (eye_convergence.h MatchDisparity): the mean colour difference of a box
// round the gaze taken half of it to the left in the left eye and half to the right in the right.
// r: that cost, -1 where most of the box is off the picture. g: the box's contrast (left eye).
#version 450 core

layout (location = 0) out vec2 result;
layout (set = 0, binding = 0) uniform sampler2D left_tex;
layout (set = 0, binding = 1) uniform sampler2D right_tex;

layout (push_constant, std140) uniform Info {
    vec4 left;  // the eye's part of its image, in UV: x, y, width, height
    vec4 right;
    vec4 gaze;  // u, v, half the box's width and height, shares of the picture
    vec4 range; // x the most, a share of the width; y the number of steps
};

const int kAcross = 16;
const int kDown = 12;

vec3 At(sampler2D tex, vec4 part, vec2 p, float blur) {
    // Two taps: finer detail than the steps between the distances would be missed.
    vec2 a = part.xy + part.zw * vec2(p.x - blur, p.y);
    vec2 b = part.xy + part.zw * vec2(p.x + blur, p.y);
    return 0.5 * (textureLod(tex, a, 0.0).rgb + textureLod(tex, b, 0.0).rgb);
}

void main() {
    float apart = ((gl_FragCoord.x - 0.5) / (range.y - 1.0) * 2.0 - 1.0) * range.x;
    float blur = 0.5 * range.x / (range.y - 1.0);
    float cost = 0.0, n = 0.0;
    vec3 sum = vec3(0.0), squares = vec3(0.0);
    for (int j = 0; j < kDown; j++) {
        for (int i = 0; i < kAcross; i++) {
            vec2 f = (vec2(float(i), float(j)) + 0.5) / vec2(float(kAcross), float(kDown));
            vec2 p = gaze.xy + (f * 2.0 - 1.0) * gaze.zw;
            vec2 l = vec2(p.x - 0.5 * apart, p.y);
            vec2 r = vec2(p.x + 0.5 * apart, p.y);
            if (min(l.x, r.x) < 0.002 || max(l.x, r.x) > 0.998 || p.y < 0.0 || p.y > 1.0) {
                continue;
            }
            vec3 a = At(left_tex, left, l, blur);
            vec3 b = At(right_tex, right, r, blur);
            vec3 d = abs(a - b);
            cost += (d.r + d.g + d.b) / 3.0;
            sum += a;
            squares += a * a;
            n += 1.0;
        }
    }
    if (n < 0.6 * float(kAcross * kDown)) {
        result = vec2(-1.0, 0.0);
        return;
    }
    vec3 mean = sum / n;
    vec3 spread = sqrt(max(squares / n - mean * mean, vec3(0.0)));
    result = vec2(cost / n, (spread.r + spread.g + spread.b) / 3.0);
}
