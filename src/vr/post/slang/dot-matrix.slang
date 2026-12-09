#version 450

// Dot Matrix (ported from libretro/slang-shaders handheld/shaders/dot.slang, Public Domain)
#pragma parameter GAP_DARK "Dot Gap Darkness" 0.68 0.3 0.95 0.04

layout(push_constant) uniform Push {
    vec4 SourceSize;
    vec4 OutputSize;
    float GAP_DARK;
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
    vec2 pix = vTexCoord * base;
    vec2 cell = fract(pix);
    vec3 c = texture(Source, (floor(pix) + 0.5) / base).rgb;
    vec2 d = abs(cell - 0.5);
    float mask = mix(params.GAP_DARK, 1.0, smoothstep(0.47, 0.36, d.x) * smoothstep(0.47, 0.36, d.y));
    vec3 gap_col = mix(c * 0.72, vec3(0.06, 0.07, 0.05) + c * 0.65, 0.25);
    FragColor = vec4(clamp(mix(gap_col, c * 1.04, mask), 0.0, 1.0), 1.0);
}
