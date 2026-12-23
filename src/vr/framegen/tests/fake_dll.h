// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen, tests only: a stand-in for Lossless.dll. A minimal PE32+ image whose RCDATA
// resources hold the 25 shader ids lsfg_dll.c looks for (id + 49), each the same no-op SPIR-V
// compute shader (local size 1, no bindings, LSFG's capabilities declared). It lets the reader, Import Lossless.dll and the
// Vulkan chain run end to end; the frames it "generates" are never written (undefined pixels).
// Or, as Lossless Scaling ships it since 2026-12-20: no SPIR-V, DXBC at the plain ids (hand-made,
// dxbc_asm.h), which write grey. Nothing of Lossless Scaling is in it.

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "vr/framegen/tests/dxbc_asm.h"

namespace PSXR::VR::FrameGen::Test {

inline std::vector<uint32_t> NoOpComputeSpirv() {
    return {
        0x07230203u, 0x00010000u, 0u, 5u, 0u,     // header: SPIR-V 1.0, bound 5
        0x00020011u, 1u,                          // OpCapability Shader
        // What LSFG's shaders need the device to have on (lsfg_chain.c, CheckDeviceCaps): the
        // validation layer checks each against the device's enabled features.
        0x00020011u, 9u,                          // OpCapability Float16
        0x00020011u, 49u,                         // OpCapability StorageImageExtendedFormats
        0x00020011u, 56u,                         // OpCapability StorageImageWriteWithoutFormat
        0x0003000Eu, 0u, 1u,                      // OpMemoryModel Logical GLSL450
        0x0005000Fu, 5u, 3u, 0x6E69616Du, 0u,     // OpEntryPoint GLCompute %3 "main"
        0x00060010u, 3u, 17u, 1u, 1u, 1u,         // OpExecutionMode %3 LocalSize 1 1 1
        0x00020013u, 1u,                          // %1 = OpTypeVoid
        0x00030021u, 2u, 1u,                      // %2 = OpTypeFunction %1
        0x00050036u, 1u, 3u, 0u, 2u,              // %3 = OpFunction %1 None %2
        0x000200F8u, 4u,                          // %4 = OpLabel
        0x000100FDu,                              // OpReturn
        0x00010038u,                              // OpFunctionEnd
    };
}

/// The 25 resource ids (Performance set: 255, 256, 280..302), plus lsfg.h's native FP16 offset
/// (the DXBC ones: without).
inline std::vector<uint32_t> FakeShaderIds(bool dxbc = false) {
    std::vector<uint32_t> ids{255u, 256u};
    for (uint32_t id = 280; id <= 302; id++) {
        ids.push_back(id);
    }
    for (uint32_t& id : ids) {
        id += dxbc ? 0u : 49u;
    }
    return ids;
}

inline std::vector<uint8_t> FakeLosslessDll(uint32_t drop_id = 0, bool dxbc = false) {
    std::vector<uint32_t> ids = FakeShaderIds(dxbc);
    if (drop_id) {
        std::erase(ids, drop_id);
    }
    std::vector<uint8_t> blobs;
    std::vector<uint32_t> starts;
    for (const uint32_t id : ids) {
        starts.push_back(static_cast<uint32_t>(blobs.size()));
        if (dxbc) {
            const std::vector<uint8_t> b = GreyShader(id);
            blobs.insert(blobs.end(), b.begin(), b.end());
        } else {
            const std::vector<uint32_t> spv = NoOpComputeSpirv();
            const auto* b = reinterpret_cast<const uint8_t*>(spv.data());
            blobs.insert(blobs.end(), b, b + spv.size() * 4);
        }
    }
    starts.push_back(static_cast<uint32_t>(blobs.size()));
    const uint32_t n = static_cast<uint32_t>(ids.size());
    // The .rsrc section: root dir (1 entry), type dir (n entries), n lang dirs (1 entry each),
    // n data entries, then the data.
    const uint32_t root = 0, type_dir = 16 + 8;
    const uint32_t lang0 = type_dir + 16 + 8 * n;
    const uint32_t data0 = lang0 + n * (16 + 8);
    const uint32_t blobs0 = data0 + n * 16;
    const uint32_t rsrc_size = blobs0 + starts[n];
    constexpr uint32_t kPe = 0x40, kOpt = kPe + 4 + 20, kOptSize = 240, kSecTab = kOpt + kOptSize;
    constexpr uint32_t kRaw = 0x200, kVa = 0x1000;
    std::vector<uint8_t> f(kRaw + rsrc_size, 0);
    const auto w16 = [&](size_t o, uint16_t v) { std::memcpy(&f[o], &v, 2); };
    const auto w32 = [&](size_t o, uint32_t v) { std::memcpy(&f[o], &v, 4); };
    w16(0, 0x5A4D);                    // MZ
    w32(0x3C, kPe);                    // e_lfanew
    w32(kPe, 0x00004550);              // PE\0\0
    w16(kPe + 4, 0x8664);              // machine
    w16(kPe + 4 + 2, 1);               // one section
    w16(kPe + 4 + 16, kOptSize);       // SizeOfOptionalHeader
    w16(kOpt, 0x020B);                 // PE32+
    w32(kOpt + 108, 16);               // NumberOfRvaAndSizes
    w32(kOpt + 112 + 2 * 8, kVa);      // the resource directory
    w32(kOpt + 112 + 2 * 8 + 4, rsrc_size);
    std::memcpy(&f[kSecTab], ".rsrc\0\0\0", 8);
    w32(kSecTab + 8, rsrc_size);       // VirtualSize
    w32(kSecTab + 12, kVa);            // VirtualAddress
    w32(kSecTab + 16, rsrc_size);      // SizeOfRawData
    w32(kSecTab + 20, kRaw);           // PointerToRawData
    const size_t b = kRaw;
    w16(b + root + 14, 1);                                 // root: one id entry
    w32(b + root + 16, 10);                                // RT_RCDATA
    w32(b + root + 20, 0x80000000u | type_dir);
    w16(b + type_dir + 14, static_cast<uint16_t>(n));      // type dir: n ids
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t lang = lang0 + i * 24;
        const uint32_t data = data0 + i * 16;
        w32(b + type_dir + 16 + 8 * i, ids[i]);
        w32(b + type_dir + 16 + 8 * i + 4, 0x80000000u | lang);
        w16(b + lang + 14, 1);
        w32(b + lang + 16, 0x409);
        w32(b + lang + 20, data);                          // a leaf
        w32(b + data, kVa + blobs0 + starts[i]);                         // data entry: RVA, size
        w32(b + data + 4, starts[i + 1] - starts[i]);
    }
    std::copy(blobs.begin(), blobs.end(), f.begin() + static_cast<long>(b + blobs0));
    return f;
}

inline bool WriteFakeLosslessDll(const std::string& path, uint32_t drop_id = 0,
                                 bool dxbc = false) {
    const std::vector<uint8_t> f = FakeLosslessDll(drop_id, dxbc);
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(f.data()), static_cast<std::streamsize>(f.size()));
    return static_cast<bool>(out);
}

} // namespace PSXR::VR::FrameGen::Test
