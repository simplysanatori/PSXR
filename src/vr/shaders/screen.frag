// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR VR screen pass: the core's picture, sampled bilinear. A libretro core's frame is the
// top-left part of its image, whose full size only the image knows: `src` is in pixels and is
// normalised by textureSize here. The cores' images hold sRGB-encoded
// values in UNORM formats; the headset's swapchains are sRGB (the compositor decodes), so the
// values are decoded here and the attachment encodes them again: the stored bytes are the game's
// own colours (Azahar's renderer does the same in vk_xr_target.cpp).
#version 450

layout(push_constant) uniform Push {
    vec4 src;
    uint flags;
} pc;

layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) in vec2 t;
layout(location = 0) out vec4 color;

vec3 ToLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
}

void main() {
    const vec2 uv = (pc.src.xy + t * pc.src.zw) / vec2(textureSize(picture, 0));
    vec3 c = texture(picture, uv).rgb;
    if ((pc.flags & 1u) != 0u) {
        c = ToLinear(c);
    }
    color = vec4(c, 1.0);
}
