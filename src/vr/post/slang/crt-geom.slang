#version 450

// CRT Geom (inspired by libretro/slang-shaders crt/shaders/crt-geom.slang, GPL-2+)
#pragma parameter CURVATURE "CRT Curvature" 0.14 0.0 0.35 0.02
#pragma parameter CORNERS "Corner Radius" 0.08 0.0 0.20 0.01
#pragma parameter SCANLINE "Scanline Strength" 0.72 0.0 1.0 0.05
#pragma parameter MASK "Aperture Mask" 0.08 0.0 0.25 0.02
#pragma parameter BRIGHT "Brightness" 1.08 0.8 1.4 0.02

layout(push_constant) uniform Push {
    vec4 SourceSize;
    vec4 OriginalSize;
    vec4 OutputSize;
    uint FrameCount;
    float CURVATURE;
    float CORNERS;
    float SCANLINE;
    float MASK;
    float BRIGHT;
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
    vec2 c = vTexCoord * 2.0 - 1.0;
    vec2 warped = c * (1.0 + vec2(c.y * c.y, c.x * c.x) * params.CURVATURE);
    vec2 uv = warped * 0.5 + 0.5;

    vec2 box = abs(warped);
    vec2 q = max(box - (1.0 - params.CORNERS), vec2(0.0));
    float edge = 1.0 - smoothstep(-0.012, 0.004, length(q) - params.CORNERS);
    if (edge <= 0.001 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        FragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 base = max(params.SourceSize.xy, vec2(1.0));
    bool rotated = base.y > base.x;
    vec2 pix = uv * base;
    vec2 f = fract(pix) - 0.5;
    float v_axis = rotated ? f.x : f.y;

    vec3 col = texture(Source, uv).rgb;
    vec3 lin = pow(max(col, vec3(0.0)), vec3(2.2));
    float lum = dot(lin, vec3(0.299, 0.587, 0.114));
    float beam = exp(-v_axis * v_axis * mix(13.0, 5.5, lum));
    float scan = mix(1.0, mix(0.28, 1.24, beam), params.SCANLINE);

    float mx = mod(floor(rotated ? gl_FragCoord.y : gl_FragCoord.x), 3.0);
    vec3 mask = vec3(1.0 - params.MASK);
    if (mx < 0.5) mask.r = 1.0 + params.MASK;
    else if (mx < 1.5) mask.g = 1.0 + params.MASK;
    else mask.b = 1.0 + params.MASK;

    float vig = clamp(1.0 - dot(warped * warped, vec2(0.14)), 0.65, 1.05);
    vec3 out_rgb = pow(clamp(lin * scan * mask * vig * params.BRIGHT, 0.0, 1.0), vec3(1.0 / 2.2));
    FragColor = vec4(out_rgb * edge, 1.0);
}
