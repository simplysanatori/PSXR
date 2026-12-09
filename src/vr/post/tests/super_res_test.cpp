// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
//
// PSXR super resolution: Azahar VR's Super Resolution tests (src/tests/video_core/
// super_resolution.cpp, fix/super-res-stabilise 3bb6fc016) without Catch2, plus PSXR's consoles'
// sizes (marked PSXR).

#include <cstdio>
#include <utility>

#include "vr/post/glsl_compile.h"
#include "vr/post/super_res.h"

namespace {

int g_failed = 0;
int g_checks = 0;
const char* g_name = "";

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        g_checks++;                                                                       \
        if (!(cond)) {                                                                    \
            std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, g_name, #cond); \
            g_failed++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace PSXR::VR::Post;
using Size = std::pair<uint32_t, uint32_t>;

void Scale() {
    g_name = "SuperResScale maps internal resolutions to clean VR upscale multipliers";
    CHECK(SuperResScale(2, SuperResMode::Off) == 2);
    CHECK(SuperResScale(1, SuperResMode::AmdCas) == 2);
    CHECK(SuperResScale(2, SuperResMode::AmdCas) == 4);
    CHECK(SuperResScale(3, SuperResMode::AmdCas) == 5);
    CHECK(SuperResScale(4, SuperResMode::AmdCas) == 6);
    CHECK(SuperResScale(5, SuperResMode::Sgsr1) == 6);
    CHECK(SuperResScale(6, SuperResMode::Sgsr1) == 6);
    CHECK(SuperResScale(8, SuperResMode::Sgsr1) == 8);
    CHECK(SuperResScale(2, SuperResMode::Sgsr2) == 4);
    CHECK(SuperResScale(3, SuperResMode::Sgsr2) == 5);
    CHECK(SuperResScale(4, SuperResMode::Sgsr2) == 6);
}

void OutputSize() {
    g_name = "SuperResOutputSize handles portrait 3DS and landscape DS/GBA without downscaling";
    // 3DS rotated portrait framebuffer: 240x400 native
    CHECK(SuperResOutputSize(240, 400, 480, 800, SuperResMode::Off) == Size(480, 800));
    CHECK(SuperResOutputSize(240, 400, 480, 800, SuperResMode::AmdCas) == Size(960, 1600));
    CHECK(SuperResOutputSize(240, 400, 720, 1200, SuperResMode::Sgsr1) == Size(1200, 2000));
    CHECK(SuperResOutputSize(240, 400, 960, 1600, SuperResMode::AmdCas) == Size(1440, 2400));
    CHECK(SuperResOutputSize(240, 400, 1440, 2400, SuperResMode::Sgsr1) == Size(1440, 2400));
    // DS landscape: 256x192 native
    CHECK(SuperResOutputSize(256, 192, 512, 384, SuperResMode::Sgsr1) == Size(1024, 768));
    CHECK(SuperResOutputSize(256, 192, 768, 576, SuperResMode::AmdCas) == Size(1280, 960));
    CHECK(SuperResOutputSize(240, 400, 480, 800, SuperResMode::Sgsr2) == Size(960, 1600));

    // PSXR: the consoles' pictures at 1x and 2x (a whole scale: Azahar's integer rule, no cap).
    g_name = "PSXR consoles";
    CHECK(SuperResOutputSize(320, 240, 640, 480, SuperResMode::AmdCas) == Size(1280, 960));
    CHECK(SuperResOutputSize(640, 448, 1280, 896, SuperResMode::Sgsr1) == Size(2560, 1792));
    CHECK(SuperResOutputSize(480, 272, 480, 272, SuperResMode::Sgsr2) == Size(960, 544));
    // Not a whole scale: 1.5x past 2x the console's size, under Azahar's 2400x1440 cap.
    CHECK(SuperResOutputSize(640, 448, 1300, 900, SuperResMode::AmdCas) == Size(1950, 1350));
    CHECK(SuperResOutputSize(640, 448, 1800, 1300, SuperResMode::AmdCas) == Size(1994, 1440));
}

void Compiles() {
    g_name = "Super Resolution built-in GLSL shaders compile to valid SPIR-V";
    for (SuperResMode m : {SuperResMode::AmdCas, SuperResMode::Sgsr1, SuperResMode::Sgsr2}) {
        std::string error;
        const auto spv = CompileGLSL(SuperResFragSource(m), ShaderStage::Fragment, &error);
        CHECK(!spv.empty());
        CHECK(!spv.empty() && spv[0] == 0x07230203u); // SPIR-V magic
        if (spv.empty()) {
            std::printf("%s: %s\n", SuperResLabel(m), error.c_str());
        }
    }
    CHECK(std::string(SuperResLabel(SuperResMode::Sgsr2)) == "SGSR 2");
}

} // namespace

int main() {
    Scale();
    OutputSize();
    Compiles();
    std::printf("super_res_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
