#version 450

// LCD3x (ported from libretro/slang-shaders handheld/shaders/lcd3x.slang, Public Domain)
#pragma parameter BRIGHTEN_SCANLINES "Scanline Brightness" 16.0 4.0 32.0 1.0
#pragma parameter BRIGHTEN_LCD "LCD Brightness" 4.0 1.0 12.0 0.5

layout(push_constant) uniform Push {
    vec4 SourceSize;
    vec4 OutputSize;
    float BRIGHTEN_SCANLINES;
    float BRIGHTEN_LCD;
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
    vec3 col = texture(Source, (floor(pix) + 0.5) / base).rgb;
    vec2 angle = 2.0 * 3.141592654 * pix;
    float yfactor = (params.BRIGHTEN_SCANLINES + sin(angle.y)) / (params.BRIGHTEN_SCANLINES + 1.0);
    const vec3 offsets = 3.141592654 * vec3(0.5, -1.0 / 6.0, -5.0 / 6.0);
    vec3 xfactors = (params.BRIGHTEN_LCD + sin(angle.x + offsets)) / (params.BRIGHTEN_LCD + 1.0);
    FragColor = vec4(clamp(yfactor * xfactors * col * 1.08, 0.0, 1.0), 1.0);
}
