// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/ui/png_write.h"

#include <algorithm>
#include <cstdio>

#include <zlib.h>

namespace PSXR::VR::Png {
namespace {

void PutBE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v >> 24));
    out.push_back(static_cast<uint8_t>(v >> 16));
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
}

void PutChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    PutBE32(out, static_cast<uint32_t>(data.size()));
    const size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    PutBE32(out, static_cast<uint32_t>(
                     crc32(0, out.data() + start, static_cast<uInt>(out.size() - start))));
}

} // namespace

bool Write(const std::string& path, const std::vector<uint8_t>& rgba, unsigned w, unsigned h,
           bool alpha) {
    const unsigned channels = alpha ? 4 : 3;
    std::vector<uint8_t> raw;
    raw.reserve((w * channels + 1) * h);
    for (unsigned y = 0; y < h; y++) {
        raw.push_back(0);
        for (unsigned x = 0; x < w; x++) {
            const uint8_t* px = &rgba[(static_cast<size_t>(y) * w + x) * 4];
            raw.insert(raw.end(), px, px + channels);
        }
    }
    uLongf zsize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> z(zsize);
    if (compress2(z.data(), &zsize, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) {
        return false;
    }
    z.resize(zsize);
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    std::vector<uint8_t> ihdr;
    PutBE32(ihdr, w);
    PutBE32(ihdr, h);
    ihdr.insert(ihdr.end(), {8, static_cast<uint8_t>(alpha ? 6 : 2), 0, 0, 0});
    PutChunk(png, "IHDR", ihdr);
    PutChunk(png, "IDAT", z);
    PutChunk(png, "IEND", {});
    FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) {
        return false;
    }
    const bool ok = std::fwrite(png.data(), 1, png.size(), fp) == png.size();
    std::fclose(fp);
    return ok;
}

bool Write(const std::string& path, const frame_xr::ui::Canvas& cv, bool alpha) {
    std::vector<uint8_t> rgba(static_cast<size_t>(cv.w) * cv.h * 4);
    for (size_t i = 0; i < cv.px.size(); i++) {
        const uint32_t p = cv.px[i];
        const uint32_t a = alpha ? (p >> 24) : 255u;
        const auto un = [&](uint32_t c) {
            return static_cast<uint8_t>(alpha && a ? std::min(255u, (c * 255u + a / 2) / a) : c);
        };
        rgba[i * 4 + 0] = un(p & 255);
        rgba[i * 4 + 1] = un((p >> 8) & 255);
        rgba[i * 4 + 2] = un((p >> 16) & 255);
        rgba[i * 4 + 3] = static_cast<uint8_t>(a);
    }
    return Write(path, rgba, static_cast<unsigned>(cv.w), static_cast<unsigned>(cv.h), alpha);
}

} // namespace PSXR::VR::Png
