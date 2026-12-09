#version 450

// CRT Pi (ported from libretro/slang-shaders crt/shaders/crt-pi.slang, GPL-2+)
#pragma parameter SCAN_DARK "Scanline Darkness" 0.38 0.1 0.9 0.04
#pragma parameter MASK_STR "Mask Strength" 0.06 0.0 0.25 0.02

layout(push_constant) uniform Push {
    vec4 SourceSize;
    vec4 OutputSize;
    uint FrameCount;
    float SCAN_DARK;
    float MASK_STR;
} params;

layout(std140, set = 0, binding = 0) uniform UBO {
    mat4 MVP;
} global;

#pragma stage vertex
layout(location = 0) in vec4 Position;
layout(location = 1) in vec2 TexCoord;
layout(location = 0) out vec2 vTexCoord;

void main() {
    gl_Position = global.MVP * Position;
    vTexCoord = TexCoord;
}

#pragma stage fragment
layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 2) uniform sampler2D Source;

void main() {
    vec2 base = max(params.SourceSize.xy, vec2(1.0));
    bool rotated = base.y > base.x;
    vec2 pix = vTexCoord * base;
    vec2 f = fract(pix) - 0.5;
    float v_axis = rotated ? f.x : f.y;

    vec3 col = texture(Source, vTexCoord).rgb;
    vec3 lin = pow(max(col, vec3(0.0)), vec3(2.2));
    float lum = dot(lin, vec3(0.299, 0.587, 0.114));
    float scan = mix(params.SCAN_DARK, 1.18, exp(-v_axis * v_axis * mix(11.0, 6.5, lum)));
    float mx = mod(floor(rotated ? gl_FragCoord.y : gl_FragCoord.x), 3.0);
    vec3 mask = vec3(1.0 - params.MASK_STR);
    if (mx < 0.5) mask.r = 1.0 + params.MASK_STR;
    else if (mx < 1.5) mask.g = 1.0 + params.MASK_STR;
    else mask.b = 1.0 + params.MASK_STR;
    FragColor = vec4(pow(clamp(lin * scan * mask, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
}
