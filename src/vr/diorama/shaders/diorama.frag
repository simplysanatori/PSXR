#version 450
// PSXR diorama: Azahar VR src/frame_xr/vis/diorama_renderer.h Shaders::kDioramaFrag (fix/super-res-stabilise db2951904),
// unchanged; compiled to SPIR-V by compile.sh (PSXR has no shader compiler at run time).
// Copyright 2026 AzaharVR contributors. Licensed under GPLv3 or any later version.
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 shape;
    vec4 layer;
    vec4 volume;
    vec4 flags;
} pc;

layout(set = 0, binding = 0) uniform sampler2DArray u_layers;

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_layer;
layout(location = 2) in float v_slice_shade;
layout(location = 3) in vec2 v_screen;
layout(location = 0) out vec4 fragColor;

vec3 LayerDebugColor(float idx) {
    int i = int(idx + 0.5) & 7;
    if (i == 0) return vec3(0.25, 0.45, 0.95);
    if (i == 1) return vec3(0.20, 0.80, 0.85);
    if (i == 2) return vec3(0.30, 0.88, 0.40);
    if (i == 3) return vec3(0.95, 0.85, 0.20);
    if (i == 4) return vec3(0.98, 0.48, 0.18);
    if (i == 5) return vec3(0.95, 0.25, 0.65);
    if (i == 6) return vec3(0.70, 0.35, 0.95);
    return vec3(0.95, 0.95, 0.95);
}

vec3 ApplyHandheldColorCorrection(vec3 rgb, int cc_mode) {
    // sRGB texture was already decoded to linear by VK_FORMAT_R8G8B8A8_SRGB.
    // Exact profi200 / hunterk matrices (operating in linear light).
    mat3 m;
    float lum = 1.0;
    if (cc_mode == 1) { // GBA
        lum = 0.91;
        m = mat3(
            0.905,  0.100,  0.1575,
            0.195,  0.650,  0.1425,
           -0.100,  0.250,  0.700);
    } else if (cc_mode == 2) { // GBC
        lum = 0.94;
        m = mat3(
            0.788,  0.078,  0.000,
            0.235,  0.706,  0.216,
           -0.023,  0.216,  0.784);
    } else if (cc_mode == 3) { // DS Lite
        lum = 0.935;
        m = mat3(
            0.930,  0.025,  0.008,
            0.140,  0.900, -0.030,
           -0.070,  0.075,  1.022);
    } else if (cc_mode == 4) { // DS Phat
        lum = 0.905;
        m = mat3(
            0.835,  0.100,  0.105,
            0.270,  0.6375, 0.175,
           -0.105,  0.2625, 0.720);
    } else {
        return rgb;
    }
    return clamp(m * (rgb * lum), 0.0, 1.0);
}

vec3 ApplyDioramaShader(vec3 rgb, vec2 uv, int shader_id, float strength) {
    if (shader_id <= 0 || strength <= 0.001) {
        return rgb;
    }
    float tex_scale = max(pc.volume.z, 1.0);
    vec2 base = max(vec2(textureSize(u_layers, 0).xy) / tex_scale, vec2(1.0));
    vec2 pix = uv * base;
    vec2 cell = fract(pix);
    vec3 styled = rgb;
    if (shader_id == 1) { // Dot Matrix
        vec2 d = abs(cell - 0.5);
        float m = mix(0.62, 1.0, smoothstep(0.47, 0.35, d.x) * smoothstep(0.47, 0.35, d.y));
        styled = rgb * m * 1.04;
    } else if (shader_id == 2) { // LCD (lcd3x)
        vec2 angle = 2.0 * 3.141592654 * pix;
        float yf = (16.0 + sin(angle.y)) / 17.0;
        vec3 xf = (4.0 + sin(angle.x + 3.141592654 * vec3(0.5, -1.0 / 6.0, -5.0 / 6.0))) / 5.0;
        styled = rgb * yf * xf * 1.08;
    } else if (shader_id == 3) { // LCD Grid (zfast)
        float bx = smoothstep(0.0, 0.14, cell.x) * smoothstep(1.0, 0.86, cell.x);
        float by = smoothstep(0.0, 0.14, cell.y) * smoothstep(1.0, 0.86, cell.y);
        int tri = int(floor(cell.x * 3.0));
        vec3 mask = tri == 0 ? vec3(1.06, 0.96, 0.96)
                  : tri == 1 ? vec3(0.96, 1.06, 0.96)
                             : vec3(0.96, 0.96, 1.06);
        styled = rgb * mix(0.74, 1.0, bx * by) * mask * 1.04;
    } else if (shader_id == 4) { // SimpleTex LCD
        float gx = smoothstep(0.0, 0.16, cell.x) * smoothstep(1.0, 0.84, cell.x);
        float gy = smoothstep(0.0, 0.16, cell.y) * smoothstep(1.0, 0.84, cell.y);
        styled = rgb * mix(0.82, 1.0, gx * gy);
    } else if (shader_id == 5 || shader_id == 6 || shader_id == 8) { // CRT scanlines + triad
        float fy = cell.y - 0.5;
        float lum = dot(rgb, vec3(0.299, 0.587, 0.114));
        float scan = mix(0.36, 1.18, exp(-fy * fy * mix(11.0, 6.0, lum)));
        float mx = mod(floor(pix.x * 3.0), 3.0);
        vec3 mask = mx < 0.5 ? vec3(1.06, 0.94, 0.94)
                  : mx < 1.5 ? vec3(0.94, 1.06, 0.94)
                             : vec3(0.94, 0.94, 1.06);
        styled = rgb * scan * mask;
        if (shader_id == 8) { // CRT Geom: subtle glass-tube vignette per plane
            vec2 vig_d = uv * 2.0 - 1.0;
            float vig = clamp(1.0 - dot(vig_d, vig_d) * 0.14, 0.72, 1.0);
            styled *= vig;
        }
    }
    return clamp(mix(rgb, styled, clamp(strength, 0.0, 1.0)), 0.0, 1.0);
}

void main() {
    vec4 c = texture(u_layers, vec3(v_uv, v_layer));
    if (c.a < 0.02) {
        discard;
    }
    int flags_bits = int(pc.flags.x + 0.5);
    int dbg = flags_bits & 15;
    int cc_mode = (flags_bits >> 4) & 7;
    int sh_id = (flags_bits >> 7) & 15;
    int casters = (flags_bits >> 11) & 255;
    int shadow_mode = (flags_bits >> 19) & 3;
    vec3 rgb = ApplyHandheldColorCorrection(c.rgb, cc_mode);
    rgb = ApplyDioramaShader(rgb, v_uv, sh_id, pc.volume.w) * v_slice_shade;

    // Shadows: the layers in front, offset away from a light at the top left. Soft: one tap per
    // caster; Strong: four taps (a softer, wider edge) and darker.
    if (shadow_mode > 0 && casters != 0) {
        vec2 texel = 1.0 / max(vec2(textureSize(u_layers, 0).xy), vec2(1.0));
        float tex_scale = max(pc.volume.z, 1.0);
        vec2 off = vec2(2.0, 3.0) * tex_scale * texel; // native pixels, at any upscale
        float shadow = 0.0;
        for (int j = 0; j < 8; j++) {
            if ((casters & (1 << j)) == 0) {
                continue;
            }
            vec2 uv = v_uv - off;
            float a;
            if (shadow_mode == 1) {
                a = texture(u_layers, vec3(uv, float(j))).a;
            } else {
                vec2 d = 1.5 * tex_scale * texel;
                a = 0.25 * (texture(u_layers, vec3(uv + vec2(-d.x, -d.y), float(j))).a +
                            texture(u_layers, vec3(uv + vec2(d.x, -d.y), float(j))).a +
                            texture(u_layers, vec3(uv + vec2(-d.x, d.y), float(j))).a +
                            texture(u_layers, vec3(uv + vec2(d.x, d.y), float(j))).a);
            }
            shadow = max(shadow, a);
        }
        rgb *= 1.0 - shadow * (shadow_mode == 1 ? 0.30 : 0.45);
    }

    // Debug tint modes (Phase 4): 1 Cyan/Red, 2 Depth Heat, 3 Layer ID
    if (dbg == 1) {
        vec3 eye_tint = pc.flags.y < 0.5 ? vec3(0.2, 1.0, 1.0) : vec3(1.0, 0.25, 0.25);
        rgb = mix(rgb, rgb * eye_tint, 0.65);
    } else if (dbg == 2) {
        float d = clamp(pc.flags.z, 0.0, 1.0);
        vec3 heat = mix(vec3(1.0, 0.3, 0.1), vec3(0.1, 0.4, 1.0), d);
        rgb = mix(rgb, heat, 0.45);
    } else if (dbg == 3) {
        rgb = mix(rgb, LayerDebugColor(v_layer), 0.45);
    }

    // Hover highlight for VR Laser Layer Picker (Phase 3)
    if (pc.flags.w > 0.01) {
        rgb = mix(rgb, vec3(1.0, 0.92, 0.35), clamp(pc.flags.w, 0.0, 0.65));
    }

    // Premultiplied alpha output matching ControllerModels' projection pass
    fragColor = vec4(rgb * c.a, c.a);
}
