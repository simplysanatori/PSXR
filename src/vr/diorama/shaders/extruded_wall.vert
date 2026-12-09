#version 450
// PSXR diorama: Azahar VR src/frame_xr/vis/diorama_renderer.h Shaders::kExtrudedWallVert (fix/super-res-stabilise db2951904),
// unchanged; compiled to SPIR-V by compile.sh (PSXR has no shader compiler at run time).
// Copyright 2026 AzaharVR contributors. Licensed under GPLv3 or any later version.
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 shape;
    vec4 layer;
    vec4 volume;
    vec4 flags;
} pc;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_meta; // x: array_layer, y: shade

layout(location = 0) out vec2 v_uv;
layout(location = 1) out float v_layer;
layout(location = 2) out float v_slice_shade;
layout(location = 3) out vec2 v_screen;

void main() {
    v_uv = in_uv;
    v_layer = in_meta.x;
    v_slice_shade = in_meta.y;
    v_screen = vec2(0.0);
    vec4 c = pc.mvp * vec4(in_pos, 1.0);
    gl_Position = vec4(c.x, -c.y, 0.5 * (c.z + c.w), c.w);
}
