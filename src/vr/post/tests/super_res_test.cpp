// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
//
// PSXR super resolution: Azahar VR's Super Resolution tests (src/tests/video_core/
// super_resolution.cpp, fix/super-res-stabilise 3bb6fc016) without Catch2, plus PSXR's consoles'
// sizes (marked PSXR).

#include <cstdio>
#include <utility>

#include <algorithm>
#include <string>

#include <cstdlib>
#include <filesystem>

#include "vr/framegen/dll_files.h"
#include "vr/framegen/tests/fake_dll.h"
#include "vr/menu/menu_settings.h"
#include "vr/post/glsl_compile.h"
#include "vr/settings_keys.h"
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

// PSXR: the rows (Azahar's names and choices), shown, locked, stored.
void MenuRows() {
    using namespace PSXR::VR;
    using namespace PSXR::VR::UI;
    g_name = "menu rows";
    SettingState state;
    const auto shown = [&](SettingId id) {
        const auto rows = GetRows(MenuSection::Display, state);
        return std::any_of(rows.begin(), rows.end(),
                           [&](const SettingRow* r) { return r->id == id; });
    };
    const auto index = [&](SettingId id) {
        const auto rows = GetRows(MenuSection::Display, state);
        return std::find_if(rows.begin(), rows.end(),
                            [&](const SettingRow* r) { return r->id == id; }) - rows.begin();
    };
    const SettingRow& row = GetSettingRow(SettingId::SuperResolution);
    CHECK(row.label == "Super Resolution" && row.scope == Scope::PerGame);
    CHECK(row.options.size() == 4 && row.options[1].label == "AMD CAS" &&
          row.options[3].label == "SGSR 2");
    // Off by default, Sharpness hidden; before Shader (Azahar's order).
    CHECK(state.Get(SettingId::SuperResolution) == 0.0);
    CHECK(shown(SettingId::SuperResolution) && !shown(SettingId::SuperResolutionSharpness));
    CHECK(index(SettingId::SuperResolution) < index(SettingId::Shader));
    state.Set(SettingId::SuperResolution, 2);
    CHECK(shown(SettingId::SuperResolutionSharpness));
    CHECK(index(SettingId::SuperResolutionSharpness) == index(SettingId::SuperResolution) + 1);
    CHECK(FormatValue(GetSettingRow(SettingId::SuperResolutionSharpness), 75) == "75%");
    // Locked in Immersive, with the approved hint.
    CHECK(GetLock(row, state) == Lock::None);
    state.Set(SettingId::ImmersiveMode, 1.0); // host3d's Immersive Mode
    CHECK(GetLock(row, state) == Lock::NoScreen);
    CHECK(GetLock(GetSettingRow(SettingId::SuperResolutionSharpness), state) == Lock::NoScreen);
    CHECK(ExplainLock(Lock::NoScreen) == "Turn off Immersive Mode to change it.");
    // Stored under Azahar's values.
    MemorySettingsStore store;
    WriteSetting(store, SettingId::SuperResolution, 3, Scope::Global, "");
    CHECK(store.GetInt(Keys::kSuperResolution, -1) == 3);
    SetDefaults(store);
    CHECK(store.GetDouble(Keys::kSuperResolutionSharpness, 0) == 75.0);
}

// PSXR frame gen: its rows after Sharpness (Azahar's order), locked until a Lossless.dll is found,
// Import shown then; nothing stored for Import.
void FrameGenRows() {
    using namespace PSXR::VR;
    using namespace PSXR::VR::UI;
    g_name = "frame gen rows";
    SettingState state;
    const auto index = [&](SettingId id) {
        const auto rows = GetRows(MenuSection::Display, state);
        const auto it = std::find_if(rows.begin(), rows.end(),
                                     [&](const SettingRow* r) { return r->id == id; });
        return it == rows.end() ? -1 : static_cast<int>(it - rows.begin());
    };
    const SettingRow& fg = GetSettingRow(SettingId::FrameGen);
    CHECK(fg.label == "Frame Generation" && fg.options.size() == 6 && fg.options[5].label == "120");
    CHECK(GetSettingRow(SettingId::FrameGenFlow).label == "Flow Scale");
    CHECK(GetSettingRow(SettingId::ImportLosslessDll).label == "Import Lossless.dll");
    // No DLL: Frame Generation locked with Azahar's note, Import shown and open, no Flow Scale.
    CHECK(GetLock(fg, state) == Lock::NoLosslessDll);
    CHECK(ExplainLock(Lock::NoLosslessDll) == "Missing Lossless.dll");
    CHECK(index(SettingId::ImportLosslessDll) == index(SettingId::FrameGen) + 1);
    CHECK(GetLock(GetSettingRow(SettingId::ImportLosslessDll), state) == Lock::None);
    CHECK(index(SettingId::FrameGenFlow) == -1);
    CHECK(index(SettingId::SuperResolution) < index(SettingId::FrameGen));
    CHECK(index(SettingId::FrameGen) < index(SettingId::Shader));
    // Found: open; Import only while it is on (Azahar), then Flow Scale.
    state.lossless_dll = true;
    CHECK(GetLock(fg, state) == Lock::None);
    CHECK(index(SettingId::ImportLosslessDll) == -1);
    state.Set(SettingId::FrameGen, 1);
    CHECK(index(SettingId::ImportLosslessDll) == index(SettingId::FrameGen) + 1);
    CHECK(index(SettingId::FrameGenFlow) == index(SettingId::FrameGen) + 2);
    CHECK(FormatValue(GetSettingRow(SettingId::FrameGenFlow), 75) == "75%");
    // Immersive: the approved hint.
    state.Set(SettingId::ImmersiveMode, 1.0); // host3d's Immersive Mode
    CHECK(GetLock(fg, state) == Lock::NoScreen);
    CHECK(GetLock(GetSettingRow(SettingId::FrameGenFlow), state) == Lock::NoScreen);
    // Per game, Off by default; Import stores nothing.
    MemorySettingsStore store;
    SetDefaults(store);
    CHECK(store.GetInt(Keys::kFrameGen, -1) == 0 && fg.scope == Scope::PerGame);
    CHECK(store.GetDouble(Keys::kFrameGenFlow, 0) == 75.0);
    // A Lossless.dll that turns up while the menu is open unlocks it without a refresh (the
    // probe's answer is read at the layout): a stand-in in the user folder.
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "psxr-fg-rows-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "home");
    setenv("HOME", (dir / "home").c_str(), 1);
    unsetenv("PSXR_LSFG_DLL");
    SettingState fresh;
    FrameGen::SetUserFolder((dir / "user").string());
    FrameGen::WaitDllProbe();
    CHECK(GetLock(fg, fresh) == Lock::NoLosslessDll);
    fs::create_directories(dir / "user/lsfg");
    CHECK(FrameGen::Test::WriteFakeLosslessDll((dir / "user/lsfg/Lossless.dll").string()));
    FrameGen::SetUserFolder((dir / "user").string()); // as the host does at start
    FrameGen::WaitDllProbe();
    CHECK(GetLock(fg, fresh) == Lock::None);
    fs::remove_all(dir, ec);
    WriteSetting(store, SettingId::ImportLosslessDll, 0, Scope::Global, "");
    SettingValue v;
    CHECK(!store.Get("", &v));
}

} // namespace

int main() {
    MenuRows();
    FrameGenRows();
    Scale();
    OutputSize();
    Compiles();
    std::printf("super_res_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
