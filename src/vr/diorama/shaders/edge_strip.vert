#version 450
// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: Edge Fill Stretch for 3D Style Stereo Screen (Azahar's EdgeMode::Stretch, which
// its GBA core does per line: a layer moved sideways repeats its outermost column into the strip
// it leaves at the picture's edge). One quad from u0 to u1 (the screen's half width is 1; past
// -1 or 1 is beyond the layer's own edge), every texel the layer's edge column `u_edge`. Same
// push block and outputs as Azahar's diorama.vert, so its diorama.frag draws it.
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 shape;   // x: half_w, y: half_h, z: curve_radius
    vec4 layer;   // x: u0, y: u1, z: array_layer, w: u_edge (0 or 1)
    vec4 volume;  // y: z offset (m, toward the viewer), as the layer's
    vec4 flags;
} pc;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out float v_layer;
layout(location = 2) out float v_slice_shade;
layout(location = 3) out vec2 v_screen;

void main() {
    int corner = gl_VertexIndex % 6;
    float cx = (corner == 1 || corner == 2 || corner == 4) ? 1.0 : 0.0;
    float cy = (corner == 2 || corner == 4 || corner == 5) ? 1.0 : 0.0;
    float u = mix(pc.layer.x, pc.layer.y, cx);
    float v = cy * 2.0 - 1.0;
    vec3 p;
    float z_off = pc.volume.y;
    if (pc.shape.z > 0.0) {
        float phi = u * pc.shape.x / pc.shape.z;
        float r = max(0.05, pc.shape.z - z_off);
        p = vec3(r * sin(phi), v * pc.shape.y, pc.shape.z - r * cos(phi));
    } else {
        p = vec3(u * pc.shape.x, v * pc.shape.y, z_off);
    }
    v_uv = vec2(pc.layer.w, 1.0 - cy);
    v_layer = pc.layer.z;
    v_slice_shade = 1.0;
    v_screen = vec2(u, v);
    vec4 c = pc.mvp * vec4(p, 1.0);
    gl_Position = vec4(c.x, -c.y, 0.5 * (c.z + c.w), c.w);
}
