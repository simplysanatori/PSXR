// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// Curated handheld/CRT shaders (ported from libretro/slang-shaders; credits in slang/LICENSES.txt)
// plus the CPU half of the runtime RetroArch .slang / .slangp loader.
//
// PSXR: from Azahar VR's vk_post_process.cpp (fix/super-res-stabilise db2951904). The shader
// bodies are Azahar's as they are; the common header lost ApplyColorCorrection (the handheld
// profiles) and SampleColor reads the picture as it is. Upstream licences, checked against
// libretro/slang-shaders: dot.slang (Themaister) and lcd3x.slang (Gigaherz) Public Domain;
// zfast_lcd and zfast_crt (Greg Hogan), crt-pi (davej) and crt-geom (cgwg, Themaister, DOLLS)
// GPL-2.0-or-later, used here under GPL-3.0-or-later.

#include "vr/post/post_shaders.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace PSXR::VR::Post {
namespace {

using u8 = uint8_t;
using u32 = uint32_t;
using s32 = int32_t;

constexpr std::string_view kBuiltinVert = R"(
#version 450 core
layout(location = 0) out vec2 v_uv;
void main() {
    vec2 pos = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    v_uv = pos;
    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Common GLSL header shared by all built-in curated fragment shaders. PSXR: Azahar's handheld
// colour correction (size_base.z) is not here; the push block keeps its layout.
constexpr std::string_view kBuiltinFragHeader = R"(
#version 450 core
precision highp float;

layout(set = 0, binding = 0) uniform sampler2D u_tex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColor;

layout(push_constant) uniform PC {
    vec4 size_io;   // xy: src size, zw: dst size
    vec4 size_base; // xy: native console pixel size, z: unused (cc_mode), w: frame_count
    vec4 params;    // x: strength (0..1), y: curvature (0..1), z: preserve_alpha (0 or 1)
                    // w: 1 no glass at all (PSXR: an Immersive picture, drawn for the head)
    vec4 uv_rect;   // xy: (left, top), zw: (right, bottom)
} pc;

// Preserve premultiplied alpha ONLY when requested. Opaque framebuffers ignore source alpha and
// output opaque alpha=1. PSXR: uv_rect is the eye's rectangle in the image's pixels (a libretro
// frame is the top-left part of a larger image), so it is divided by the image's size here.
vec4 SampleColor(vec2 uv) {
    vec2 mapped_uv = mix(pc.uv_rect.xy, pc.uv_rect.zw, uv) / vec2(textureSize(u_tex, 0));
    vec4 s = texture(u_tex, mapped_uv);
    if (pc.params.z > 0.5) {
        vec3 rgb = s.a > 0.001 ? clamp(s.rgb / s.a, 0.0, 1.0) : vec3(0.0);
        return vec4(rgb, s.a);
    }
    return vec4(s.rgb, 1.0);
}
)";

// 0: plain copy (Azahar's Colour Correction only pass with its correction off)
constexpr std::string_view kFragColorOnly = R"(
void main() {
    vec4 s = SampleColor(v_uv);
    fragColor = vec4(s.rgb * s.a, s.a);
}
)";

// 1: Dot Matrix (ported from libretro/slang-shaders handheld/shaders/dot.slang, Public Domain)
constexpr std::string_view kFragDotMatrix = R"(
void main() {
    vec2 base = max(pc.size_base.xy, vec2(1.0));
    vec2 pix = v_uv * base;
    vec2 cell = fract(pix);
    vec2 center_uv = (floor(pix) + 0.5) / base;
    vec4 s = SampleColor(center_uv);
    vec3 c = s.rgb;

    // Classic crisp Game Boy dot matrix: subtle rounded square dot inside each hardware pixel
    vec2 d = abs(cell - 0.5);
    float edge_x = smoothstep(0.47, 0.36, d.x);
    float edge_y = smoothstep(0.47, 0.36, d.y);
    float dot_mask = mix(0.68, 1.0, edge_x * edge_y);

    // Slight bright LCD backing tint in the pixel gap so dark areas keep authentic contrast
    vec3 gap_col = mix(c * 0.72, vec3(0.06, 0.07, 0.05) + c * 0.65, 0.25);
    vec3 styled = clamp(mix(gap_col, c * 1.04, dot_mask), 0.0, 1.0);
    vec3 out_rgb = mix(c, styled, clamp(pc.params.x, 0.0, 1.0));
    fragColor = vec4(out_rgb * s.a, s.a);
}
)";

// 2: LCD (lcd3x, ported from libretro/slang-shaders handheld/shaders/lcd3x.slang, Public Domain)
constexpr std::string_view kFragLcd3x = R"(
void main() {
    vec2 base = max(pc.size_base.xy, vec2(1.0));
    vec2 pix = v_uv * base;
    vec2 center_uv = (floor(pix) + 0.5) / base;
    vec4 s = SampleColor(center_uv);
    vec3 col = s.rgb;

    const float kBrightenScanlines = 16.0;
    const float kBrightenLcd = 4.0;
    const vec3 kOffsets = 3.141592654 * vec3(1.0 / 2.0, 1.0 / 2.0 - 2.0 / 3.0, 1.0 / 2.0 - 4.0 / 3.0);

    vec2 angle = 2.0 * 3.141592654 * pix;
    float yfactor = (kBrightenScanlines + sin(angle.y)) / (kBrightenScanlines + 1.0);
    vec3 xfactors = (kBrightenLcd + sin(angle.x + kOffsets)) / (kBrightenLcd + 1.0);
    vec3 styled = clamp(yfactor * xfactors * col * 1.08, 0.0, 1.0);
    vec3 out_rgb = mix(col, styled, clamp(pc.params.x, 0.0, 1.0));
    fragColor = vec4(out_rgb * s.a, s.a);
}
)";

// 3: LCD Grid (zfast_lcd, ported from libretro/slang-shaders handheld/shaders/zfast_lcd.slang, GPL-2+)
constexpr std::string_view kFragZfastLcd = R"(
void main() {
    vec2 base = max(pc.size_base.xy, vec2(1.0));
    vec2 pix = v_uv * base;
    vec2 cell = fract(pix);
    vec2 center_uv = (floor(pix) + 0.5) / base;
    vec4 s = SampleColor(center_uv);
    vec3 col = s.rgb;

    // Crisp low-cost LCD border darkening along each hardware pixel boundary
    float border_x = smoothstep(0.0, 0.14, cell.x) * smoothstep(1.0, 0.86, cell.x);
    float border_y = smoothstep(0.0, 0.14, cell.y) * smoothstep(1.0, 0.86, cell.y);
    float grid = mix(0.76, 1.0, border_x * border_y);

    // Subtle RGB subpixel triad shimmer
    float sub = fract(cell.x * 3.0);
    int tri = int(floor(cell.x * 3.0));
    vec3 mask = tri == 0 ? vec3(1.06, 0.96, 0.96)
              : tri == 1 ? vec3(0.96, 1.06, 0.96)
                         : vec3(0.96, 0.96, 1.06);
    float soft_sub = mix(0.96, 1.0, smoothstep(0.0, 0.25, sub) * smoothstep(1.0, 0.75, sub));
    vec3 styled = clamp(col * grid * mask * soft_sub * 1.04, 0.0, 1.0);
    vec3 out_rgb = mix(col, styled, clamp(pc.params.x, 0.0, 1.0));
    fragColor = vec4(out_rgb * s.a, s.a);
}
)";

// 5: CRT (crt-pi, ported from libretro/slang-shaders crt/shaders/crt-pi.slang, GPL-2+)
constexpr std::string_view kFragCrtPi = R"(
void main() {
    vec2 base = max(pc.size_base.xy, vec2(1.0));
    bool rotated = base.y > base.x; // 3DS LCD buffers are rotated 90 degrees (240x400)
    vec2 uv_in = v_uv;
    float k_curv = clamp(pc.params.y, 0.0, 1.0) * 0.10;
    if (k_curv > 0.001) {
        vec2 c = uv_in * 2.0 - 1.0;
        c *= 1.0 + vec2(c.y * c.y, c.x * c.x) * k_curv;
        uv_in = c * 0.5 + 0.5;
        if (any(lessThan(uv_in, vec2(0.0))) || any(greaterThan(uv_in, vec2(1.0)))) {
            fragColor = vec4(0.0, 0.0, 0.0, 0.0);
            return;
        }
    }
    vec2 texcoord = uv_in * base;
    vec2 texcoord_in_pixels = floor(texcoord) + 0.5;
    vec2 f = fract(texcoord) - 0.5;

    float h_axis = rotated ? f.y : f.x;
    float v_axis = rotated ? f.x : f.y;
    float hx = h_axis * h_axis * h_axis * 4.0;
    vec2 sample_uv = rotated
        ? vec2(texcoord_in_pixels.x / base.x, (texcoord_in_pixels.y + hx * 0.35) / base.y)
        : vec2((texcoord_in_pixels.x + hx * 0.35) / base.x, texcoord_in_pixels.y / base.y);
    vec4 s = SampleColor(clamp(sample_uv, 0.0, 1.0));
    vec3 col = s.rgb;

    vec3 lin = pow(max(col, vec3(0.0)), vec3(2.2));
    float lum = dot(lin, vec3(0.299, 0.587, 0.114));
    float scan_weight = exp(-v_axis * v_axis * mix(11.0, 6.5, lum));
    float scan = mix(0.38, 1.18, scan_weight);

    float mx = mod(floor(rotated ? gl_FragCoord.y : gl_FragCoord.x), 3.0);
    vec3 mask = mx < 0.5 ? vec3(1.06, 0.94, 0.94)
              : mx < 1.5 ? vec3(0.94, 1.06, 0.94)
                         : vec3(0.94, 0.94, 1.06);
    vec3 crt_rgb = pow(clamp(lin * scan * mask, 0.0, 1.0), vec3(1.0 / 2.2));
    vec3 out_rgb = mix(col, crt_rgb, clamp(pc.params.x, 0.0, 1.0));
    fragColor = vec4(out_rgb * s.a, s.a);
}
)";

// 6: Fast CRT (zfast_crt, ported from libretro/slang-shaders crt/shaders/zfast_crt.slang, GPL-2+)
constexpr std::string_view kFragZfastCrt = R"(
void main() {
    vec2 base = max(pc.size_base.xy, vec2(1.0));
    bool rotated = base.y > base.x;
    vec2 uv_in = v_uv;
    float k_curv = clamp(pc.params.y, 0.0, 1.0) * 0.10;
    if (k_curv > 0.001) {
        vec2 c = uv_in * 2.0 - 1.0;
        c *= 1.0 + vec2(c.y * c.y, c.x * c.x) * k_curv;
        uv_in = c * 0.5 + 0.5;
        if (any(lessThan(uv_in, vec2(0.0))) || any(greaterThan(uv_in, vec2(1.0)))) {
            fragColor = vec4(0.0, 0.0, 0.0, 0.0);
            return;
        }
    }
    vec2 pix = uv_in * base;
    vec2 p = floor(pix) + 0.5;
    vec2 f = pix - p;
    vec2 uv = (p + f * f * f * 2.0) / base;
    vec4 s = SampleColor(clamp(uv, 0.0, 1.0));
    vec3 col = s.rgb;

    float lum = max(max(col.r, col.g), col.b);
    float scan_y = abs(rotated ? f.x : f.y);
    float scan = 1.0 - mix(0.36, 0.14, lum) * smoothstep(0.15, 0.5, scan_y);
    float mask_odd = mod(floor(rotated ? gl_FragCoord.y : gl_FragCoord.x), 2.0);
    vec3 mask = mix(vec3(1.04, 0.96, 1.04), vec3(0.96, 1.04, 0.96), mask_odd);
    vec3 styled = clamp(col * scan * mask * 1.06, 0.0, 1.0);
    vec3 out_rgb = mix(col, styled, clamp(pc.params.x, 0.0, 1.0));
    fragColor = vec4(out_rgb * s.a, s.a);
}
)";

// 7: CRT Geom (inspired by libretro/slang-shaders crt/shaders/crt-geom.slang, GPL-2+)
// Curved CRT glass barrel geometry, rounded tube corners, subtle corner vignette, beam scanlines,
// and RGB aperture grille. Respects rotated 3DS buffers and live Curvature + Strength sliders.
constexpr std::string_view kFragCrtGeom = R"(
void main() {
    vec2 base = max(pc.size_base.xy, vec2(1.0));
    bool rotated = base.y > base.x;
    float curv_amt = clamp(pc.params.y, 0.0, 1.0);
    float strength = clamp(pc.params.x, 0.0, 1.0);

    // Barrel CRT tube warp around screen center
    vec2 c = v_uv * 2.0 - 1.0;
    float glass = 1.0 - pc.params.w; // PSXR: 0 flat to the edges
    float k = (0.04 + curv_amt * 0.24) * glass;
    vec2 warped = c * (1.0 + vec2(c.y * c.y, c.x * c.x) * k);
    vec2 uv = warped * 0.5 + 0.5;

    // Rounded CRT glass corners + soft anti-aliased mask
    vec2 corner_box = abs(warped);
    float radius = 0.04 + curv_amt * 0.10;
    vec2 q = max(corner_box - (1.0 - radius), vec2(0.0));
    float corner_dist = length(q) - radius;
    float edge_mask = mix(1.0, 1.0 - smoothstep(-0.012, 0.004, corner_dist), glass);
    if (edge_mask <= 0.001 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        fragColor = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    vec2 pix = uv * base;
    vec2 p = floor(pix) + 0.5;
    vec2 f = fract(pix) - 0.5;
    float h_axis = rotated ? f.y : f.x;
    float v_axis = rotated ? f.x : f.y;

    // Cubic horizontal beam interpolation (sharp pixels with smooth CRT phosphor rolloff)
    float hx = h_axis * h_axis * h_axis * 4.0;
    vec2 sample_uv = rotated
        ? vec2(p.x / base.x, (p.y + hx * 0.40) / base.y)
        : vec2((p.x + hx * 0.40) / base.x, p.y / base.y);
    vec4 s = SampleColor(clamp(sample_uv, 0.0, 1.0));
    vec3 raw = s.rgb;

    // Linear-light beam scanlines (brighter lines bloom wider, darker lines stay crisp)
    vec3 lin = pow(max(raw, vec3(0.0)), vec3(2.2));
    float lum = dot(lin, vec3(0.299, 0.587, 0.114));
    float beam = exp(-v_axis * v_axis * mix(13.0, 5.5, lum));
    float scan = mix(0.28, 1.24, beam);

    // Subtle RGB phosphor triad mask
    float mx = mod(floor(rotated ? gl_FragCoord.y : gl_FragCoord.x), 3.0);
    vec3 mask = mx < 0.5 ? vec3(1.08, 0.93, 0.93)
              : mx < 1.5 ? vec3(0.93, 1.08, 0.93)
                         : vec3(0.93, 0.93, 1.08);

    // Gentle glass corner vignette
    float vig = 1.0 - dot(warped * warped, vec2(0.11 + curv_amt * 0.08)) * glass;
    vec3 crt = pow(clamp(lin * scan * mask * clamp(vig, 0.65, 1.05), 0.0, 1.0), vec3(1.0 / 2.2));
    vec3 out_rgb = mix(raw, crt, strength);
    float out_a = s.a * edge_mask;
    fragColor = vec4(out_rgb * out_a, out_a);
}
)";

std::string_view TrimView(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

std::string StripQuotes(std::string_view s) {
    s = TrimView(s);
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        s.remove_prefix(1);
        s.remove_suffix(1);
    }
    return std::string(s);
}

std::filesystem::path PathFromUtf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string PathToUtf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string LowerExt(const std::filesystem::path& p) {
    std::string ext = PathToUtf8(p.extension());
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext;
}

std::string ReadTextFile(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return {};
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Column-major ortho(0, 1, 0, 1, -1, 1) matching RetroArch's Vulkan MVP matrix.
constexpr std::array<float, 16> kOrthoMvp = {
    2.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 2.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 1.0f, 0.0f,
   -1.0f,-1.0f, 0.0f, 1.0f,
};

void ParseBlockMembers(std::string_view block_body, std::vector<std::string>& out_members) {
    std::size_t pos = 0;
    while (pos < block_body.size()) {
        const std::size_t semi = block_body.find(';', pos);
        if (semi == std::string_view::npos) {
            break;
        }
        std::string_view stmt = TrimView(block_body.substr(pos, semi - pos));
        pos = semi + 1;
        // Strip single-line comments inside the block
        while (stmt.rfind("//", 0) == 0) {
            const auto nl = stmt.find('\n');
            if (nl == std::string_view::npos) {
                stmt = {};
                break;
            }
            stmt = TrimView(stmt.substr(nl + 1));
        }
        if (stmt.empty()) {
            continue;
        }
        // Last identifier token before ';' is the member name
        const auto sp = stmt.find_last_of(" \t\r\n");
        if (sp != std::string_view::npos) {
            std::string name(TrimView(stmt.substr(sp + 1)));
            if (!name.empty()) {
                out_members.push_back(std::move(name));
            }
        }
    }
}

} // namespace

void PackSlangMembers(const std::vector<std::string>& members,
                      const std::unordered_map<std::string, float>& param_map,
                      const std::array<float, 4>& src_sz, const std::array<float, 4>& orig_sz,
                      const std::array<float, 4>& out_sz, u32 frame_count,
                      std::vector<u8>& buf) {
    buf.clear();
    const auto align_to = [&](std::size_t a) {
        while (buf.size() % a != 0) {
            buf.push_back(0);
        }
    };
    const auto push_bytes = [&](const void* ptr, std::size_t n) {
        const auto* b = static_cast<const u8*>(ptr);
        buf.insert(buf.end(), b, b + n);
    };
    for (const std::string& m : members) {
        if (m == "MVP") {
            align_to(16);
            push_bytes(kOrthoMvp.data(), sizeof(kOrthoMvp));
        } else if (m == "SourceSize") {
            align_to(16);
            push_bytes(src_sz.data(), sizeof(src_sz));
        } else if (m == "OriginalSize") {
            align_to(16);
            push_bytes(orig_sz.data(), sizeof(orig_sz));
        } else if (m == "OutputSize" || m == "FinalViewportSize") {
            align_to(16);
            push_bytes(out_sz.data(), sizeof(out_sz));
        } else if (m == "FrameCount") {
            align_to(4);
            push_bytes(&frame_count, sizeof(frame_count));
        } else if (m == "FrameDirection") {
            align_to(4);
            const s32 dir = 1;
            push_bytes(&dir, sizeof(dir));
        } else {
            align_to(4);
            const auto it = param_map.find(m);
            const float v = it != param_map.end() ? it->second : 0.0f;
            push_bytes(&v, sizeof(v));
        }
    }
    align_to(16);
}

SlangPresetSpec ParseSlangPresetFile(const std::filesystem::path& path) {
    SlangPresetSpec spec{};
    const std::string ext = LowerExt(path);
    if (ext == ".slang") {
        spec.passes.push_back({PathToUtf8(path), true});
        return spec;
    }
    if (ext != ".slangp") {
        return spec;
    }
    const std::string text = ReadTextFile(path);
    if (text.empty()) {
        return spec;
    }
    const std::filesystem::path base_dir = path.parent_path();
    std::unordered_map<std::string, std::string> kv;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        // Strip '#' comments outside quotes
        bool in_q = false;
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '"') {
                in_q = !in_q;
            } else if (line[i] == '#' && !in_q) {
                line.resize(i);
                break;
            }
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key(TrimView(std::string_view(line).substr(0, eq)));
        const std::string val = StripQuotes(std::string_view(line).substr(eq + 1));
        if (!key.empty()) {
            kv[key] = val;
        }
    }
    int num_shaders = 0;
    if (const auto it = kv.find("shaders"); it != kv.end()) {
        try {
            num_shaders = std::clamp(std::stoi(it->second), 0, 8);
        } catch (...) {
            num_shaders = 0;
        }
    }
    for (int i = 0; i < num_shaders; ++i) {
        const std::string skey = "shader" + std::to_string(i);
        const auto it = kv.find(skey);
        if (it == kv.end() || it->second.empty()) {
            continue;
        }
        const std::filesystem::path resolved = (base_dir / PathFromUtf8(it->second)).lexically_normal();
        bool linear = true;
        if (const auto fl = kv.find("filter_linear" + std::to_string(i)); fl != kv.end()) {
            linear = (fl->second == "true" || fl->second == "1");
        }
        spec.passes.push_back({PathToUtf8(resolved), linear});
    }
    // Parse numeric parameter overrides (any key not starting with shader/filter_/scale_/etc.)
    for (const auto& [k, v] : kv) {
        if (k == "shaders" || k == "textures" || k.rfind("shader", 0) == 0 ||
            k.rfind("filter_", 0) == 0 || k.rfind("scale_", 0) == 0 || k.rfind("wrap_", 0) == 0 ||
            k.rfind("mipmap_", 0) == 0 || k.rfind("float_", 0) == 0 || k.rfind("srgb_", 0) == 0 ||
            k.rfind("alias", 0) == 0) {
            continue;
        }
        try {
            std::size_t idx = 0;
            const float f = std::stof(v, &idx);
            if (idx > 0) {
                spec.param_overrides[k] = f;
            }
        } catch (...) {
        }
    }
    return spec;
}

SlangSplitResult SplitSlangSource(std::string_view source,
                                  const std::unordered_map<std::string, float>& overrides) {
    SlangSplitResult res{};
    enum class Stage { Common, Vertex, Fragment };
    Stage stage = Stage::Common;

    std::string common_buf;
    std::string vert_buf;
    std::string frag_buf;

    std::size_t pos = 0;
    while (pos <= source.size()) {
        const std::size_t nl = source.find('\n', pos);
        std::string_view line = source.substr(pos, nl == std::string_view::npos ? source.size() - pos : nl - pos);
        pos = nl == std::string_view::npos ? source.size() + 1 : nl + 1;
        std::string_view trimmed = TrimView(line);

        if (trimmed.rfind("#pragma ", 0) == 0) {
            std::string_view rest = TrimView(trimmed.substr(8));
            if (rest.rfind("stage ", 0) == 0) {
                std::string_view st = TrimView(rest.substr(6));
                if (st == "vertex") {
                    stage = Stage::Vertex;
                } else if (st == "fragment") {
                    stage = Stage::Fragment;
                }
            } else if (rest.rfind("parameter ", 0) == 0) {
                // #pragma parameter NAME "Description" default min max [step]
                std::string_view p = TrimView(rest.substr(10));
                const auto sp = p.find_first_of(" \t");
                if (sp != std::string_view::npos) {
                    const std::string pname(p.substr(0, sp));
                    const auto q1 = p.find('"', sp);
                    const auto q2 = q1 != std::string_view::npos ? p.find('"', q1 + 1) : std::string_view::npos;
                    if (q2 != std::string_view::npos) {
                        std::string_view nums = TrimView(p.substr(q2 + 1));
                        try {
                            float def_val = std::stof(std::string(nums));
                            if (const auto ov = overrides.find(pname); ov != overrides.end()) {
                                def_val = ov->second;
                            }
                            res.params.emplace_back(pname, def_val);
                        } catch (...) {
                        }
                    }
                }
            }
            continue; // strip all #pragma lines (format, name, parameter, stage)
        }

        // Track sampler binding numbers for Source / Original
        if (trimmed.find("sampler2D") != std::string_view::npos &&
            trimmed.find("binding") != std::string_view::npos) {
            const auto bp = trimmed.find("binding");
            const auto eq = trimmed.find('=', bp);
            if (eq != std::string_view::npos) {
                try {
                    const u32 b = static_cast<u32>(std::stoul(std::string(TrimView(trimmed.substr(eq + 1)))));
                    if (trimmed.find("Source") != std::string_view::npos) {
                        res.source_binding = b;
                    } else if (trimmed.find("Original") != std::string_view::npos) {
                        res.original_binding = b;
                    }
                } catch (...) {
                }
            }
        }

        auto& dst = stage == Stage::Common ? common_buf : (stage == Stage::Vertex ? vert_buf : frag_buf);
        dst.append(line);
        dst.push_back('\n');
    }

    // Parse push_constant and binding-0 UBO member layouts from common + stage sources
    const std::string combined = common_buf + "\n" + vert_buf + "\n" + frag_buf;
    if (const auto pc_at = combined.find("push_constant"); pc_at != std::string::npos) {
        const auto lb = combined.find('{', pc_at);
        const auto rb = lb != std::string::npos ? combined.find('}', lb) : std::string::npos;
        if (rb != std::string::npos) {
            res.has_push = true;
            ParseBlockMembers(std::string_view(combined).substr(lb + 1, rb - lb - 1), res.push_members);
        }
    }
    if (const auto ubo_at = combined.find("std140"); ubo_at != std::string::npos) {
        const auto u_kw = combined.find("uniform", ubo_at);
        const auto lb = u_kw != std::string::npos ? combined.find('{', u_kw) : std::string::npos;
        const auto rb = lb != std::string::npos ? combined.find('}', lb) : std::string::npos;
        if (rb != std::string::npos) {
            res.has_ubo = true;
            ParseBlockMembers(std::string_view(combined).substr(lb + 1, rb - lb - 1), res.ubo_members);
        }
    }

    res.vertex_glsl = common_buf + vert_buf;
    res.fragment_glsl = common_buf + frag_buf;
    return res;
}

std::pair<u32, u32> PostProcessOutputSize(u32 base_w, u32 base_h, u32 src_w, u32 src_h,
                                          PostShaderId shader) {
    if (shader == PostShaderId::Off) {
        return {src_w, src_h};
    }
    const u32 bw = base_w > 0 ? base_w : src_w;
    const u32 bh = base_h > 0 ? base_h : src_h;
    u32 w = std::max(src_w, bw * 4u);
    u32 h = std::max(src_h, bh * 4u);
    // Cap output target at 1600x1200 to keep per-eye GPU budget < 0.3 ms on mobile GPUs
    if (w > 1600u || h > 1200u) {
        const float s = std::min(1600.0f / static_cast<float>(w), 1200.0f / static_cast<float>(h));
        w = std::max(1u, static_cast<u32>(std::round(static_cast<float>(w) * s)));
        h = std::max(1u, static_cast<u32>(std::round(static_cast<float>(h) * s)));
    }
    return {w, h};
}

std::pair<u32, u32> PostOutputSizeWhole(u32 base_w, u32 base_h, u32 src_w, u32 src_h,
                                        PostShaderId shader) {
    const auto [w, h] = PostProcessOutputSize(base_w, base_h, src_w, src_h, shader);
    if (shader == PostShaderId::Off || shader == PostShaderId::Custom || base_w == 0 ||
        base_h == 0) {
        return {w, h};
    }
    u32 k = std::max(1u, std::min(w / base_w, h / base_h));
    // The CRTs weigh each line by its distance from the line's middle: at 2 pixels a line both
    // rows weigh the same and the scanlines vanish (PS2's 448 lines under the cap). 3 at least,
    // while that stays within 2048x1536 (a picture whose console size isn't known stays as is).
    if (UsesCurvature(shader) && k < 3 && base_w * 3 <= 2048u && base_h * 3 <= 1536u) {
        k = std::max(k, 3u);
    }
    return {base_w * k, base_h * k};
}

u32 NativeScale(std::string_view console, u32 width, u32 height) {
    (void)width;
    u32 lines = 0;
    if (console == "PS1") {
        lines = 240;
    } else if (console == "PS2") {
        lines = 448;
    } else if (console == "PSP") {
        lines = 272;
    }
    if (lines == 0 || height == 0) {
        return 1;
    }
    const u32 k = (height + lines / 2) / lines;
    return std::max(1u, k);
}

std::string_view BuiltinVertSource() {
    return kBuiltinVert;
}

std::string_view BuiltinFragHeader() { // PSXR super resolution
    return kBuiltinFragHeader;
}

std::string BuiltinFragSource(PostShaderId shader) {
    std::string s{kBuiltinFragHeader};
    switch (shader) {
    case PostShaderId::DotMatrix:
        s += kFragDotMatrix;
        break;
    case PostShaderId::Lcd3x:
        s += kFragLcd3x;
        break;
    case PostShaderId::ZfastLcd:
        s += kFragZfastLcd;
        break;
    case PostShaderId::CrtPi:
        s += kFragCrtPi;
        break;
    case PostShaderId::ZfastCrt:
        s += kFragZfastCrt;
        break;
    case PostShaderId::CrtGeom:
        s += kFragCrtGeom;
        break;
    default:
        s += kFragColorOnly;
        break;
    }
    return s;
}

bool BuiltinFilterLinear(PostShaderId shader) {
    return shader == PostShaderId::CrtPi || shader == PostShaderId::ZfastCrt ||
           shader == PostShaderId::CrtGeom;
}

bool UsesCurvature(PostShaderId shader) {
    return BuiltinFilterLinear(shader);
}

std::vector<PostShaderId> ShadersFor(std::string_view console) {
    using enum PostShaderId;
    if (console == "PS1" || console == "PS2") {
        return {Off, CrtGeom, CrtPi, ZfastCrt, Custom};
    }
    // PSP, and no console (every choice): Azahar's 3DS order with Dot Matrix after the LCDs.
    return {Off, Lcd3x, ZfastLcd, DotMatrix, CrtGeom, CrtPi, ZfastCrt, Custom};
}

const char* ShaderLabel(PostShaderId shader) {
    switch (shader) {
    case PostShaderId::Off:
        return "Off";
    case PostShaderId::DotMatrix:
        return "Dot Matrix";
    case PostShaderId::Lcd3x:
        return "LCD (lcd3x)";
    case PostShaderId::ZfastLcd:
        return "LCD Grid (zfast)";
    case PostShaderId::SimpleTexLcd:
        return "SimpleTex LCD";
    case PostShaderId::CrtPi:
        return "CRT (crt-pi)";
    case PostShaderId::ZfastCrt:
        return "Fast CRT (zfast)";
    case PostShaderId::Custom:
        return "Custom (.slang)";
    case PostShaderId::CrtGeom:
        return "CRT Geom";
    }
    return "";
}

} // namespace PSXR::VR::Post
