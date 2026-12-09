#version 450

// LCD Grid (ported from libretro/slang-shaders handheld/shaders/zfast_lcd.slang, GPL-2+)
#pragma parameter BORDER_DARK "Grid Border" 0.76 0.4 0.98 0.02

layout(push_constant) uniform Push {
    vec4 SourceSize;
    vec4 OutputSize;
    float BORDER_DARK;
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
    vec3 col = texture(Source, (floor(pix) + 0.5) / base).rgb;
    float bx = smoothstep(0.0, 0.14, cell.x) * smoothstep(1.0, 0.86, cell.x);
    float by = smoothstep(0.0, 0.14, cell.y) * smoothstep(1.0, 0.86, cell.y);
    float grid = mix(params.BORDER_DARK, 1.0, bx * by);
    int tri = int(floor(cell.x * 3.0));
    vec3 mask = tri == 0 ? vec3(1.06, 0.96, 0.96)
              : tri == 1 ? vec3(0.96, 1.06, 0.96)
                         : vec3(0.96, 0.96, 1.06);
    FragColor = vec4(clamp(col * grid * mask * 1.04, 0.0, 1.0), 1.0);
}
