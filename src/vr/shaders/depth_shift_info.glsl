// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR host3d: the push constants and depth reads of Azahar VR's Depth Shift passes
// (vk_depth_shift.cpp FRAG / MAP_FRAG / MAPPED_FRAG, db2951904), shared by the map and eye passes.
//
// map: the source pixel of an output pixel. src: the source rectangle's right and bottom edge
// (clamps), the clear depth, reversed. shift: the eye's signed shift in source pixels, the axis
// (always 0, x, in PSXR), the source's range along it. conv: the middle of the source (x0, y0, x1,
// y1). extra: the sky's tolerance, the near limit, debug view, q_c (0: from the middle here).
// layer: x before_tex on (never in PSXR: no scene-before-layers picture), y the clear depth is a
// flat layer (PS1: where nothing 3D was drawn), z HUD Depth's shift for this eye, w W-buffer.
// more (PSXR): x the source's pixels per console pixel, y the source rectangle's left, z its top,
// w Convergence's shift of this eye in source pixels.
layout (push_constant, std140) uniform Info {
    vec4 map;
    vec4 src;
    vec4 shift;
    vec4 conv;
    vec4 extra;
    vec4 layer;
    vec4 more;
};

ivec2 Clamped(vec2 p) {
    return clamp(ivec2(floor(p)), ivec2(more.yz), ivec2(src.xy) - 1);
}
