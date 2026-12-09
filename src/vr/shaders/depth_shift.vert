// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR host3d: Azahar VR's Depth Shift vertex shader (vk_depth_shift.cpp VERT, db2951904): one
// triangle over the viewport. Compiled to depth_shift_spv.h by shaders/compile_depth_shift.sh.
#version 450 core

void main() {
    float x = float((gl_VertexIndex & 1) << 2);
    float y = float((gl_VertexIndex & 2) << 1);
    gl_Position = vec4(x - 1.0, y - 1.0, 0.0, 1.0);
}
