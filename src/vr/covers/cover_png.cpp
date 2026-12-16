// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/covers/cover_png.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include <zlib.h>

namespace PSXR::VR::Covers {

namespace {

uint32_t Be32(const uint8_t* p) {
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
}

int Paeth(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

constexpr uint32_t kMaxSide = 4096;

} // namespace

std::optional<FrameXr::Menu::GameIcon> DecodePng(std::string_view bytes) {
    static constexpr uint8_t kSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    const auto* p = reinterpret_cast<const uint8_t*>(bytes.data());
    if (bytes.size() < 8 + 25 || !std::equal(kSig, kSig + 8, p)) {
        return std::nullopt;
    }
    std::size_t at = 8;
    uint32_t w = 0, h = 0;
    int depth = 0, type = -1;
    std::vector<uint8_t> idat;
    std::array<uint8_t, 256 * 4> palette{};
    for (int i = 0; i < 256; i++) {
        palette[static_cast<std::size_t>(i) * 4 + 3] = 255;
    }
    bool seen_end = false;
    while (at + 12 <= bytes.size()) {
        const uint32_t len = Be32(p + at);
        const std::string_view tag(bytes.data() + at + 4, 4);
        if (len > bytes.size() - at - 12) {
            return std::nullopt;
        }
        const uint8_t* d = p + at + 8;
        if (tag == "IHDR" && len >= 13) {
            w = Be32(d);
            h = Be32(d + 4);
            depth = d[8];
            type = d[9];
            if (d[10] != 0 || d[11] != 0 || d[12] != 0) { // compression, filter, interlace
                return std::nullopt;
            }
        } else if (tag == "PLTE") {
            for (uint32_t i = 0; i < len / 3 && i < 256; i++) {
                palette[i * 4] = d[i * 3];
                palette[i * 4 + 1] = d[i * 3 + 1];
                palette[i * 4 + 2] = d[i * 3 + 2];
            }
        } else if (tag == "tRNS" && type == 3) {
            for (uint32_t i = 0; i < len && i < 256; i++) {
                palette[i * 4 + 3] = d[i];
            }
        } else if (tag == "IDAT") {
            idat.insert(idat.end(), d, d + len);
        } else if (tag == "IEND") {
            seen_end = true;
            break;
        }
        at += 12 + len;
    }
    if (!seen_end || w == 0 || h == 0 || w > kMaxSide || h > kMaxSide) {
        return std::nullopt;
    }
    int channels = 0;
    switch (type) {
    case 0: channels = 1; break;
    case 2: channels = 3; break;
    case 3: channels = 1; break;
    case 4: channels = 2; break;
    case 6: channels = 4; break;
    default: return std::nullopt;
    }
    if (depth != 8 && !(type == 3 && (depth == 1 || depth == 2 || depth == 4))) {
        return std::nullopt;
    }
    const std::size_t bits = static_cast<std::size_t>(channels) * static_cast<std::size_t>(depth);
    const std::size_t stride = (static_cast<std::size_t>(w) * bits + 7) / 8;
    const std::size_t bpp = std::max<std::size_t>(1, bits / 8);
    std::vector<uint8_t> raw((stride + 1) * h);
    uLongf raw_len = static_cast<uLongf>(raw.size());
    if (uncompress(raw.data(), &raw_len, idat.data(), static_cast<uLong>(idat.size())) != Z_OK ||
        raw_len != raw.size()) {
        return std::nullopt;
    }
    std::vector<uint8_t> prev(stride, 0), line(stride);
    FrameXr::Menu::GameIcon out;
    out.w = static_cast<int>(w);
    out.h = static_cast<int>(h);
    out.rgba.resize(static_cast<std::size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* src = raw.data() + y * (stride + 1);
        const uint8_t filter = src[0];
        for (std::size_t x = 0; x < stride; x++) {
            const int a = x >= bpp ? line[x - bpp] : 0;
            const int b = prev[x];
            const int c = x >= bpp ? prev[x - bpp] : 0;
            int v = src[1 + x];
            switch (filter) {
            case 0: break;
            case 1: v += a; break;
            case 2: v += b; break;
            case 3: v += (a + b) / 2; break;
            case 4: v += Paeth(a, b, c); break;
            default: return std::nullopt;
            }
            line[x] = static_cast<uint8_t>(v);
        }
        uint8_t* dst = out.rgba.data() + static_cast<std::size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; x++, dst += 4) {
            switch (type) {
            case 0: dst[0] = dst[1] = dst[2] = line[x]; dst[3] = 255; break;
            case 2: dst[0] = line[x * 3]; dst[1] = line[x * 3 + 1]; dst[2] = line[x * 3 + 2]; dst[3] = 255; break;
            case 4: dst[0] = dst[1] = dst[2] = line[x * 2]; dst[3] = line[x * 2 + 1]; break;
            case 6: std::copy(&line[x * 4], &line[x * 4] + 4, dst); break;
            case 3: {
                const std::size_t bit = static_cast<std::size_t>(x) * static_cast<std::size_t>(depth);
                const int shift = 8 - depth - static_cast<int>(bit % 8);
                const int index = (line[bit / 8] >> shift) & ((1 << depth) - 1);
                std::copy(&palette[static_cast<std::size_t>(index) * 4],
                          &palette[static_cast<std::size_t>(index) * 4] + 4, dst);
                break;
            }
            }
        }
        std::swap(prev, line);
    }
    return out;
}

} // namespace PSXR::VR::Covers
