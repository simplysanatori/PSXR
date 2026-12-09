// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR VR screen pass: one triangle that covers the viewport (the eye's region of the target);
// `t` runs 0..1 across it for the fragment shader. Compiled to screen_spv.h by shaders/compile.sh.
#version 450

layout(push_constant) uniform Push {
    vec4 src;   // x, y, w, h of the eye's rectangle in the source image, in its pixels
    uint flags; // 1: the target stores sRGB: write linear values
} pc;

layout(location = 0) out vec2 t;

void main() {
    // (0,0) (2,0) (0,2): the triangle whose inner half-square is the rectangle.
    t = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(t * 2.0 - 1.0, 0.0, 1.0);
}
