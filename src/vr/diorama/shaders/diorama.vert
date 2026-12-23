#version 450
// PSXR diorama: Azahar VR src/frame_xr/vis/diorama_renderer.h Shaders::kDioramaVert (fix/super-res-stabilise db2951904),
// compiled to SPIR-V by compile.sh (PSXR has no shader compiler at run time). Changed for PSXR: volume_mode 4, 3D Style
// Stereo Screen, draws only the part of the layer from u = layer.z to volume.y: what the screen's frame shows of it.
// Copyright 2026 AzaharVR contributors. Licensed under GPLv3 or any later version.
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 shape;   // x: half_w, y: half_h, z: curve_radius, w: cols (packed cols + rows*65536)
    vec4 layer;   // x: z_offset, y: array_layer, z: slice_dz, w: slice_count
    vec4 volume;  // x: volume_mode, y: relief_m, z: tex_scale (1 or 2), w: unused
    vec4 flags;   // x: debug_tint, y: eye_index, z: depth_norm, w: highlight
} pc;

layout(set = 0, binding = 0) uniform sampler2DArray u_layers;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out float v_layer;
layout(location = 2) out float v_slice_shade;
layout(location = 3) out vec2 v_screen;

void main() {
    int packed_grid = int(pc.shape.w + 0.5);
    int cols = max(packed_grid & 0xFFFF, 1);
    int rows = max((packed_grid >> 16) & 0xFFFF, 1);
    int cell = gl_VertexIndex / 6;
    int corner = gl_VertexIndex % 6;
    int col = cell % cols;
    int row = cell / cols;

    float cx = (corner == 1 || corner == 2 || corner == 4) ? 1.0 : 0.0;
    float cy = (corner == 2 || corner == 4 || corner == 5) ? 1.0 : 0.0;

    float s = (float(col) + cx) / float(cols);
    float t = (float(row) + cy) / float(rows);
    float u = s * 2.0 - 1.0;
    float v = t * 2.0 - 1.0;
    if (pc.volume.x > 3.5) { // PSXR: a vertex past the frame goes to its edge
        u = clamp(u, pc.layer.z, pc.volume.y);
        s = u * 0.5 + 0.5;
    }
    vec2 uv = vec2(s, 1.0 - t);

    // Instance 0 is the backmost slice, instance (N-1) is the front face so back-to-front alpha
    // blending composites cleanly.
    float slice_count = max(pc.layer.w, 1.0);
    float slice_t = slice_count > 1.5 ? float(gl_InstanceIndex) / (slice_count - 1.0) : 1.0;
    float z_off = pc.layer.x - (1.0 - slice_t) * pc.layer.z;

    // Gentle interior-only luminance micro-relief for Bas-Relief (volume_mode == 2).
    // Extruded (volume_mode == 3) keeps crisp flat front/back caps flush with the extruded walls
    // so pixel art never warps or bulges.
    if (pc.volume.x > 1.5 && pc.volume.x < 2.5) {
        vec4 texel = textureLod(u_layers, vec3(uv, pc.layer.y), 0.0);
        if (texel.a > 0.05) {
            vec2 step_uv = 2.0 / max(vec2(textureSize(u_layers, 0).xy), vec2(1.0));
            float a_l = textureLod(u_layers, vec3(uv - vec2(step_uv.x, 0.0), pc.layer.y), 0.0).a;
            float a_r = textureLod(u_layers, vec3(uv + vec2(step_uv.x, 0.0), pc.layer.y), 0.0).a;
            float a_u = textureLod(u_layers, vec3(uv - vec2(0.0, step_uv.y), pc.layer.y), 0.0).a;
            float a_d = textureLod(u_layers, vec3(uv + vec2(0.0, step_uv.y), pc.layer.y), 0.0).a;
            float interior = step(0.05, min(min(a_l, a_r), min(a_u, a_d)));
            float lum = dot(texel.rgb, vec3(0.299, 0.587, 0.114));
            z_off += lum * pc.volume.y * interior;
        }
    }

    vec3 p;
    if (pc.shape.z > 0.0) {
        float phi = u * pc.shape.x / pc.shape.z;
        float r_layer = max(0.05, pc.shape.z - z_off);
        p = vec3(r_layer * sin(phi), v * pc.shape.y, pc.shape.z - r_layer * cos(phi));
    } else {
        p = vec3(u * pc.shape.x, v * pc.shape.y, z_off);
    }

    v_uv = uv;
    v_layer = pc.layer.y;
    v_slice_shade = mix(0.72, 1.0, slice_t);
    v_screen = vec2(u, v);

    vec4 c = pc.mvp * vec4(p, 1.0);
    gl_Position = vec4(c.x, -c.y, 0.5 * (c.z + c.w), c.w);
}
