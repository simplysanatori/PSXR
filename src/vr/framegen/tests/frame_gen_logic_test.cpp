// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
//
// PSXR frame gen: Azahar VR's Frame Generation tests (src/tests/frame_xr/steam_frame_features.cpp,
// fix/super-res-stabilise 3bb6fc016: "Lossless Scaling FrameGen pacer, target FPS, DLL paths, and
// projection path" without the projection path, which PSXR does not have, and "Import
// Lossless.dll") without Catch2; then PSXR's: the DLL reader on a stand-in DLL (fake_dll.h), the
// probe and Import Lossless.dll's choices.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <chrono>
#include <vector>

#include "vr/framegen/dll_files.h"
#include "vr/framegen/frame_gen_logic.h"
#include "vr/framegen/frame_gen_place.h"
#include "vr/framegen/lsfg/lsfg.h"
#include "vr/framegen/tests/fake_dll.h"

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
#define CHECK_FALSE(cond) CHECK(!(cond))
#define REQUIRE(cond) CHECK(cond)

bool Approx(float a, float b) {
    return std::fabs(a - b) < 1e-5f;
}

using namespace PSXR::VR::FrameGen;

void PacerAndPaths() {
    g_name = "Lossless Scaling FrameGen pacer, target FPS, DLL paths";
    CHECK_FALSE(FrameGenEnabled(0));
    CHECK(FrameGenEnabled(1));
    CHECK(FrameGenEnabled(5));
    CHECK(FrameGenFixedMultiplier(1) == 2);
    CHECK(FrameGenFixedMultiplier(2) == 3);
    CHECK(FrameGenTargetFps(3) == 60);
    CHECK(FrameGenTargetFps(4) == 90);
    CHECK(FrameGenTargetFps(5) == 120);
    CHECK(Approx(FrameGenFlowScale(10), 0.25f));
    CHECK(Approx(FrameGenFlowScale(75), 0.75f));
    CHECK(Approx(FrameGenFlowScale(150), 1.0f));

    // Fixed 3x (mode 2) on 30 FPS game (33.33ms) at 90 Hz (11.11ms ticks): slots 0 -> 1 -> 2
    FrameGenPacer p;
    constexpr int64_t k30 = 33'333'333;
    constexpr int64_t k60 = 16'666'667;
    constexpr int64_t k90 = 11'111'111;
    CHECK(p.OnGameFrame(100'000'000, 2) == 2);
    CHECK(p.OnGameFrame(100'000'000 + k30, 2) == 2);
    CHECK(p.PickSlot(100'000'000 + k30, true) == 0);
    CHECK(p.PickSlot(100'000'000 + k30 + k90, true) == 1);
    CHECK(p.PickSlot(100'000'000 + k30 + 2 * k90, true) == 2);
    // Paused / stalled game falls back to real frame (slot cur_ngen)
    CHECK(p.PickSlot(100'000'000 + k30 + 5 * k30, true) == 2);
    // Not warmed up -> real frame
    CHECK(p.PickSlot(100'000'000 + k30, false) == 2);

    // Target 120 FPS (mode 5) on 30 FPS game -> 3 generated frames (4x total!)
    FrameGenPacer p120;
    int64_t t = 1'000'000'000;
    for (int i = 0; i < 6; i++) {
        t += k30;
        p120.OnGameFrame(t, 5);
    }
    CHECK(p120.OnGameFrame(t + k30, 5) == 3);

    // Target 90 FPS (mode 4) on 60 FPS game -> fractional 1.5x (alternating 1 and 0 gens)
    FrameGenPacer p90;
    t = 1'000'000'000;
    for (int i = 0; i < 20; i++) {
        t += k60;
        p90.OnGameFrame(t, 4);
    }
    int sum_gens = 0;
    for (int i = 0; i < 6; i++) {
        t += k60;
        sum_gens += p90.OnGameFrame(t, 4);
    }
    CHECK(sum_gens == 3); // 6 game frames + 3 generated = 9 outputs (exact 1.5x = 90 FPS)

    // Target 60 FPS (mode 3) on 60 FPS game -> automatic bypass (0 gens)
    CHECK(p90.OnGameFrame(t + k60, 3) == 0);

    const auto linux_paths =
        CandidateLosslessDllPaths("/u/user/", "/u/profile", "/override/Lossless.dll", false);
    REQUIRE(linux_paths.size() >= 4);
    CHECK(linux_paths[0] == "/override/Lossless.dll");
    CHECK(linux_paths[1] == "/u/user/lsfg/Lossless.dll");

    const auto android_paths = CandidateLosslessDllPaths("/data/files", "", "", true);
    REQUIRE(android_paths.size() >= 3);
    CHECK(android_paths[0] == "/data/files/lsfg/Lossless.dll");

    // Display refresh cap (GameNative PR #2484 style): 60 FPS x2 on 90 Hz yields 60+30 = 90 FPS
    // (1 generated frame every other source frame), never wasting GPU on 120 FPS.
    FrameGenPacer p_cap90;
    t = 1'000'000'000;
    for (int i = 0; i < 20; i++) {
        t += k60;
        p_cap90.OnGameFrame(t, 1, 90.0f);
    }
    int cap90_gens = 0;
    for (int i = 0; i < 6; i++) {
        t += k60;
        cap90_gens += p_cap90.OnGameFrame(t, 1, 90.0f);
    }
    CHECK(cap90_gens == 3);

    // 40 FPS x2 on 60 Hz panel yields 40+20 = 60 FPS (1 generated frame every other source frame)
    constexpr int64_t k40 = 25'000'000;
    FrameGenPacer p_cap60;
    t = 1'000'000'000;
    for (int i = 0; i < 20; i++) {
        t += k40;
        p_cap60.OnGameFrame(t, 1, 60.0f);
    }
    int cap60_gens = 0;
    for (int i = 0; i < 6; i++) {
        t += k40;
        cap60_gens += p_cap60.OnGameFrame(t, 1, 60.0f);
    }
    CHECK(cap60_gens == 3);

    // Target 120 on a 72 Hz headset caps cleanly to 72 FPS (60 -> 72 = 1 gen every 5 source frames)
    FrameGenPacer p_cap72;
    t = 1'000'000'000;
    for (int i = 0; i < 20; i++) {
        t += k60;
        p_cap72.OnGameFrame(t, 5, 72.0f);
    }
    int cap72_gens = 0;
    for (int i = 0; i < 10; i++) {
        t += k60;
        cap72_gens += p_cap72.OnGameFrame(t, 5, 72.0f);
    }
    CHECK(cap72_gens == 2);

    // FrameGenRateCounter tracks unique generated + real frames over 1-second windows (30 -> 90 FPS)
    FrameGenRateCounter rc;
    bool pub = false;
    int64_t rt = 1'000'000'000;
    for (uint64_t f = 1; f <= 31; ++f) {
        pub |= rc.NotePresented(rt, f, 0, true);
        rt += k90;
        pub |= rc.NotePresented(rt, f, 1, true);
        rt += k90;
        pub |= rc.NotePresented(rt, f, 2, false);
        rt += k90;
    }
    REQUIRE(pub);
    CHECK(rc.published.generated_fps >= 58u);
    CHECK(rc.published.generated_fps <= 62u);
    CHECK(rc.published.total_fps >= 88u);
    CHECK(rc.published.total_fps <= 92u);

    // 30-in-60 game paced by unique picture serial (33.33ms intervals) at 120 Hz with Target 60:
    // generates 1 frame per unique picture (+30 -> 60 FPS total) instead of bypassing as 60 FPS.
    FrameGenPacer p30_t60;
    FrameGenRateCounter rc60;
    constexpr int64_t k120 = 8'333'333;
    int64_t t30 = 1'000'000'000;
    bool pub60 = false;
    for (uint64_t pic = 1; pic <= 36; ++pic) {
        const int ngen = p30_t60.OnGameFrame(t30, 3, 120.0f);
        if (pic >= 6) {
            CHECK(ngen == 1);
        }
        for (int r = 0; r < 4; ++r) {
            const int64_t now = t30 + r * k120;
            const int slot = p30_t60.PickSlot(now, pic >= 2 && ngen > 0);
            const bool is_gen = (pic >= 2 && ngen > 0 && slot < ngen);
            pub60 |= rc60.NotePresented(now, pic, is_gen ? slot : ngen, is_gen);
        }
        t30 += k30;
    }
    REQUIRE(pub60);
    CHECK(rc60.published.generated_fps >= 28u);
    CHECK(rc60.published.generated_fps <= 32u);
    CHECK(rc60.published.total_fps >= 58u);
    CHECK(rc60.published.total_fps <= 62u);

    // PSXR: what the session passes at 120 Hz (the gate's 60 different pictures a second): a
    // 30 fps game at 2x gets 1 frame a picture; a 60 fps game at 2x gets none (it is at 60
    // already, Azahar's bypass).
    g_name = "PSXR: the pacing gate's rate";
    FrameGenPacer p30;
    FrameGenPacer p60;
    t = 1'000'000'000;
    int64_t t6 = t;
    int g30 = 0, g60 = 0;
    for (int i = 0; i < 30; i++) {
        t += k30;
        t6 += k60;
        const int a = p30.OnGameFrame(t, 1, 60.0f);
        const int b = p60.OnGameFrame(t6, 1, 60.0f);
        if (i >= 10) {
            g30 += a;
            g60 += b;
        }
    }
    CHECK(g30 == 20);
    CHECK(g60 == 0);
}

// AzaharVR: Import Lossless.dll: only Lossless Scaling's DLL is copied, to the first place Frame
// Generation looks; afterwards it looks again at once.
void Import() {
    g_name = "Import Lossless.dll: checked, copied where Frame Generation looks first";
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "psxr-lsfg-import-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string user = (dir / "user").string();
    CHECK(ImportedLosslessDllPath(user) == CandidateLosslessDllPaths(user, "", "", false)[0]);
    CHECK(ImportedLosslessDllPath(user + "/") == ImportedLosslessDllPath(user));
    // No file, and a file that is not a DLL: nothing copied
    CHECK(ImportLosslessDll((dir / "missing.dll").string(), user) == LosslessImport::NotRead);
    {
        std::ofstream f(dir / "Lossless.dll", std::ios::binary);
        f << "not a PE image";
    }
    CHECK(ImportLosslessDll((dir / "Lossless.dll").string(), user) == LosslessImport::NotLossless);
    CHECK(!fs::exists(ImportedLosslessDllPath(user)));
    CHECK(std::string(LosslessImportToast(LosslessImport::NotLossless)) ==
          "Not Lossless Scaling's Lossless.dll");
    // A failed run's state looks again
    SetFrameGenState(FrameGenState::MissingDll);
    g_frame_gen_recheck.store(false);
    RequestFrameGenRecheck();
    CHECK(GetFrameGenState() == FrameGenState::Off);
    CHECK(g_frame_gen_recheck.exchange(false));
    SetFrameGenState(FrameGenState::Active);
    RequestFrameGenRecheck();
    CHECK(GetFrameGenState() == FrameGenState::Active); // a running one keeps running
    g_frame_gen_recheck.store(false);
    SetFrameGenState(FrameGenState::Off);
    fs::remove_all(dir, ec);
}

// PSXR: the reader on a stand-in DLL (25 no-op shaders), a DLL missing one, the copy, the probe.
void StandIn() {
    g_name = "PSXR: the DLL reader and import on a stand-in";
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "psxr-lsfg-standin-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "home/Downloads");
    // HOME has nothing of Steam's: only what the test puts there.
    setenv("HOME", (dir / "home").c_str(), 1);
    unsetenv("PSXR_LSFG_DLL");
    const std::string user = (dir / "user").string();
    SetUserFolder(user);
    CHECK(!LosslessDllFound());
    WaitDllProbe();
    CHECK(!LosslessDllFound());
    CHECK(ImportChoices().empty());

    const std::string good = (dir / "home/Downloads/Lossless.dll").string();
    const std::string short_one = (dir / "short.dll").string();
    CHECK(Test::WriteFakeLosslessDll(good));
    CHECK(Test::WriteFakeLosslessDll(short_one, 290 + 49));
    CHECK(lsfg_dll_validate(good.c_str()) == LSFG_OK);
    CHECK(lsfg_dll_validate(short_one.c_str()) == LSFG_MISSING_SHADERS);
    lsfg_modules mods{};
    CHECK(lsfg_dll_load(good.c_str(), &mods) == LSFG_OK);
    CHECK(mods.n == LSFG_NMODULES);
    CHECK(lsfg_module_get(&mods, LSFG_SH_GENERATE) != nullptr);
    CHECK(lsfg_module_get(&mods, 302) && lsfg_module_get(&mods, 302)->words[0] == 0x07230203u);
    lsfg_modules_free(&mods);

    // Import Lossless.dll offers it, copies it, and the probe finds the copy.
    const auto choices = ImportChoices();
    CHECK(choices.size() == 1 && choices[0] == good);
    CHECK(ShownPath(good) == "~/Downloads/Lossless.dll");
    CHECK(ImportLosslessDll(short_one, user) == LosslessImport::NotLossless);
    ImportLosslessDllAsync(good);
    bool done = false;
    for (int i = 0; i < 500 && !done; i++) {
        LastImport(&done);
        if (!done) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    CHECK(done && LastImport(nullptr) == LosslessImport::Imported);
    CHECK(fs::exists(ImportedLosslessDllPath(user)));
    LosslessDllFound();
    WaitDllProbe();
    CHECK(LosslessDllFound());
    // The user folder's own copy is not offered again.
    CHECK(ImportChoices().size() == 1);
    g_frame_gen_recheck.store(false);
    SetFrameGenState(FrameGenState::Off);
    fs::remove_all(dir, ec);
}

// PSXR (extends Azahar): which cadences keep Azahar's placement, and the placer on a PAL game.
void Placement() {
    g_name = "PSXR: even cadences keep Azahar's placement";
    CHECK(EvenCadence(30, OutputHz(1, 30, 120), 120));  // 2x at 120 Hz
    CHECK(EvenCadence(30, OutputHz(2, 30, 90), 90));    // 3x at 90 Hz
    CHECK(EvenCadence(30, OutputHz(5, 30, 120), 120));  // 30 -> 120
    CHECK(EvenCadence(30, OutputHz(4, 30, 90), 90));    // 30 -> 90
    CHECK(EvenCadence(60, OutputHz(5, 60, 120), 120));  // 60 -> 120
    CHECK(EvenCadence(29.2, OutputHz(1, 29.2, 120), 120)); // a game a little under 30
    CHECK(!EvenCadence(50, OutputHz(5, 50, 120), 120)); // PAL 50 -> 120
    CHECK(!EvenCadence(50, OutputHz(4, 50, 90), 90));   // PAL 50 -> 90
    CHECK(!EvenCadence(25, OutputHz(5, 25, 120), 120)); // 25 -> 120
    CHECK(!EvenCadence(30, OutputHz(2, 30, 120), 120)); // 3x at 120 Hz (90 on 120)

    g_name = "PSXR: the placer, PAL 50 -> 120";
    // Game frames every 20 ms, seen at the next 120 Hz refresh; each refresh's content time
    // should step 50/120 of a game frame, whatever refresh a frame was seen at.
    constexpr double kP = 1e9 / 120.0, kI = 20'000'000.0;
    FrameGenPlacer pl;
    float alphas[5];
    int count = 0;
    uint64_t n = 0;
    double next_arrival = 0;
    std::vector<double> shown;
    for (int r = 0; r < 1200; r++) {
        const int64_t now = static_cast<int64_t>(1e9 + r * kP);
        if (static_cast<double>(now) >= 1e9 + next_arrival) {
            n++;
            next_arrival += kI;
            count = pl.OnArrival(now, n, kI, kP, 0.5 * kP, alphas, 5);
            CHECK(count >= 1 && count <= 3);
        }
        if (n < 2) {
            continue;
        }
        const double a = pl.AlphaNow(now, n, 0.5 * kP);
        double pick = 1.0; // the real frame
        for (int g = 0; g < count; g++) {
            if (alphas[g] <= a + 0.5 * kP / kI) {
                pick = alphas[g];
            }
        }
        if (a >= 0.999) {
            pick = 1.0;
        }
        shown.push_back(static_cast<double>(n - 1) + pick);
    }
    int even = 0, total = 0;
    for (std::size_t i = 200; i + 1 < shown.size(); i++) {
        total++;
        even += std::fabs((shown[i + 1] - shown[i]) - 50.0 / 120.0) < 0.02 ? 1 : 0;
    }
    std::printf("placer: %d of %d refreshes step 50/120 of a game frame\n", even, total);
    CHECK(even >= total * 99 / 100);
}

} // namespace

int main() {
    Placement();
    PacerAndPaths();
    Import();
    StandIn();
    std::printf("frame_gen_logic_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
