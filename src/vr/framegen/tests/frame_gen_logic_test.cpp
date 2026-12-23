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
#include <utility>
#include <algorithm>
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

    // Lossless Scaling since 2026-12-20: DXBC only, at the plain ids. Read, translated, imported.
    const std::string dxbc = (dir / "dxbc.dll").string();
    const std::string dxbc_short = (dir / "dxbc-short.dll").string();
    const std::string dxbc_bad = (dir / "dxbc-bad.dll").string();
    CHECK(Test::WriteFakeLosslessDll(dxbc, 0, true));
    CHECK(Test::WriteFakeLosslessDll(dxbc_short, 290, true));
    CHECK(lsfg_dll_validate(dxbc.c_str()) == LSFG_OK);
    CHECK(lsfg_dll_validate(dxbc_short.c_str()) == LSFG_MISSING_SHADERS);
    CHECK(lsfg_dll_load(dxbc.c_str(), &mods) == LSFG_OK && mods.n == LSFG_NMODULES);
    CHECK(lsfg_module_get(&mods, 302) && lsfg_module_get(&mods, 302)->words[0] == 0x07230203u);
    lsfg_modules_free(&mods);
    CHECK(ImportLosslessDll(dxbc, (dir / "user2").string()) == LosslessImport::Imported);
    CHECK(fs::exists(ImportedLosslessDllPath((dir / "user2").string())));
    {
        // A shader that can't be translated (its last instruction, ret, is broken).
        std::vector<uint8_t> f = Test::FakeLosslessDll(0, true);
        f[f.size() - 4] ^= 0x40;
        std::ofstream(dxbc_bad, std::ios::binary)
            .write(reinterpret_cast<const char*>(f.data()), static_cast<std::streamsize>(f.size()));
        CHECK(lsfg_dll_validate(dxbc_bad.c_str()) == LSFG_TRANSLATION_FAILED);
        CHECK(lsfg_dll_load(dxbc_bad.c_str(), &mods) == LSFG_TRANSLATION_FAILED && mods.n == 0);
    }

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

// ---- Azahar VR 596945f91 (src/tests/frame_xr/steam_frame_features.cpp "Frame Generation:"),
// without Catch2. Plus PSXR's: the XR thread missing a refresh.

/// A small fixed jitter source (record times wobble around the refresh), the same every run.
struct Jitter {
    uint32_t state = 12345u;
    int64_t Next(int64_t amp_ns) {
        if (amp_ns <= 0) {
            return 0;
        }
        state = state * 1664525u + 1013904223u;
        return static_cast<int64_t>((state >> 8) % static_cast<uint32_t>(2 * amp_ns + 1)) -
               amp_ns;
    }
};

struct FrameGenRun {
    double bad_pct = 0.0;    ///< refreshes (show refreshes) that showed a frame twice or skipped
    double placed_pct = 0.0; ///< refreshes on the placed path
};

/// Frame Generation as frame_gen.cpp runs it, for `secs` seconds: game frames every
/// 1e9 / game_fps from `phase` refreshes in, taken at the next refresh (a show refresh, when
/// placed at every k-th), recorded with up to `jitter_ns` of wobble. `placement` off: the pacer
/// alone, its slot picked at the refresh's start (`half` off) or middle. Counted from 5 s in:
/// a refresh whose shown content moved by less or more than half a step off the even step
/// (game_fps / out_fps game frames).
/// PSXR: `miss_every` > 0: every that many refreshes the XR thread misses one (xrWaitFrame skips
/// it: no call, nothing shown); `by_count`: the show refresh picked by counting calls (PSXR's
/// 6a0404748) instead of by time.
FrameGenRun RunFrameGen(double game_fps, float hz, uint32_t mode, double out_fps, double phase,
                        int64_t jitter_ns, bool placement, bool half = true, int secs = 15,
                        int miss_every = 0, bool by_count = false) {
    const double interval = 1e9 / game_fps;
    const double refresh_ns = 1e9 / hz;
    FrameGenPacer pacer;
    FrameGenPlacement place;
    Jitter jit;
    double next_game = phase * refresh_ns;
    bool waiting = false;
    uint64_t n = 0;
    uint64_t calls = 0;
    std::vector<std::pair<int, double>> shown; // (refresh, content)
    int placed_refreshes = 0, called_refreshes = 0;
    const int from = static_cast<int>(hz) * 5;
    for (int r = 0; r < static_cast<int>(hz) * secs; r++) {
        const int64_t now = static_cast<int64_t>(1e9 + r * refresh_ns) + jit.Next(jitter_ns);
        if (static_cast<double>(now) - 1e9 >= next_game) {
            waiting = true;
            next_game += interval;
        }
        if (miss_every > 0 && r % miss_every == miss_every / 2) {
            continue; // missed: this refresh repeats what the one before showed
        }
        const bool show = by_count ? (!place.placed || place.show_k <= 1 ||
                                      calls % static_cast<uint64_t>(place.show_k) == 0)
                                   : place.ShowRefresh(now, hz);
        calls++;
        if (waiting && (show || n == 0)) {
            waiting = false;
            n++;
            pacer.OnGameFrame(now, mode, hz);
            if (placement) {
                place.OnGameFrame(now, mode, static_cast<double>(pacer.interval_ns), hz);
            }
        }
        const double nd = static_cast<double>(n);
        called_refreshes += r >= from ? 1 : 0;
        if (place.placed) {
            placed_refreshes += r >= from ? 1 : 0;
            const int pick = place.Pick(now, hz, show, n >= 2);
            shown.push_back({r, pick < place.ngen ? nd - 1.0 + place.alpha[pick] : nd});
        } else {
            const int g = pacer.cur_ngen;
            const int slot = pacer.PickSlot(
                now + (half ? static_cast<int64_t>(FrameGenPlacement::HalfRefreshNs(hz)) : 0),
                n >= 2 && g > 0);
            shown.push_back({r, slot < g ? nd - 1.0 + (slot + 1.0) / (g + 1.0) : nd});
        }
    }
    // What each refresh showed (a missed one: the one before's), then Azahar's count over every
    // k-th refresh.
    const int total_r = static_cast<int>(hz) * secs;
    std::vector<double> by_refresh(static_cast<std::size_t>(total_r), 0.0);
    std::size_t j = 0;
    double last = 0.0;
    for (int r = 0; r < total_r; r++) {
        if (j < shown.size() && shown[j].first == r) {
            last = shown[j++].second;
        }
        by_refresh[static_cast<std::size_t>(r)] = last;
    }
    const int k = std::max(1, static_cast<int>(std::lround(hz / out_fps)));
    const double step = game_fps / out_fps;
    int bad = 0, total = 0;
    for (std::size_t i = static_cast<std::size_t>(from); i + k < by_refresh.size(); i += k) {
        total++;
        bad += std::fabs((by_refresh[i + k] - by_refresh[i]) - step) > 0.5 * step ? 1 : 0;
    }
    return {100.0 * bad / std::max(1, total), 100.0 * placed_refreshes / std::max(1, called_refreshes)};
}

void FrameGenWholePath() {
    g_name = "Frame Generation: 60 -> 120 shows each frame once (the slot for mid-refresh)";
    {
        constexpr double kRefresh = 1e9 / 120.0;
        const auto doubles = [&](int64_t offset) {
            FrameGenPacer p;
            Jitter jit;
            int twice = 0;
            for (int f = 0; f < 600; f++) {
                const int64_t t0 =
                    static_cast<int64_t>(1e9 + 2 * f * kRefresh) + jit.Next(300'000);
                const int64_t t1 =
                    static_cast<int64_t>(1e9 + (2 * f + 1) * kRefresh) + jit.Next(300'000);
                p.OnGameFrame(t0, 1, 120.0f);
                const int a = p.PickSlot(t0 + offset, f >= 2);
                const int b = p.PickSlot(t1 + offset, f >= 2);
                if (f >= 20 && p.cur_ngen > 0 && a == b) {
                    twice++;
                }
            }
            return twice;
        };
        CHECK(doubles(0) > 100); // the old pick: shown twice, often
        CHECK(doubles(static_cast<int64_t>(FrameGenPlacement::HalfRefreshNs(120.0f))) == 0);
    }

    g_name = "Frame Generation: even cadences keep the pacer, uneven ones are placed";
    CHECK(EvenCadence(59.8261, OutputHz(1, 59.8261, 120), 120));
    CHECK(!EvenCadence(60, OutputHz(4, 60, 90), 90));   // 60 -> 90
    CHECK(!EvenCadence(60, OutputHz(1, 60, 90), 90));   // 2x at 90 Hz (capped at 90)
    CHECK(!EvenCadence(25, OutputHz(3, 25, 120), 120)); // 25 -> 60 at 120 Hz
    {
        // Even: never placed, a hitch included.
        FrameGenPlacement pl;
        int64_t t = 1'000'000'000;
        for (int i = 0; i < 300; i++) {
            const int64_t interval = i == 150 ? 50'000'000 : 16'666'667;
            t += interval;
            pl.OnGameFrame(t, 1, static_cast<double>(interval), 120.0f);
            CHECK_FALSE(pl.placed);
        }
    }
    {
        // Uneven: placed after 20 game frames; back to the pacer when the game turns even.
        FrameGenPlacement pl;
        int64_t t = 1'000'000'000;
        int switched_at = -1;
        for (int i = 0; i < 60; i++) {
            t += 16'666'667;
            pl.OnGameFrame(t, 4, 16'666'667.0, 90.0f);
            if (pl.placed && switched_at < 0) {
                switched_at = i;
            }
        }
        CHECK(switched_at == 19);
        for (int i = 0; i < 120; i++) { // 30 -> 90 is even
            t += 33'333'333;
            pl.OnGameFrame(t, 4, 33'333'333.0, 90.0f);
        }
        CHECK_FALSE(pl.placed);
        CHECK(pl.ngen == 0);
    }
    // An even game whose frames land right on a refresh boundary is seen a refresh early or
    // late: the pacer's quick average wobbles, the window's doesn't. Never placed.
    CHECK(RunFrameGen(60, 120.0f, 1, 120, 0.0, 0, true).placed_pct == 0.0);
    CHECK(RunFrameGen(60, 120.0f, 1, 120, 0.0, 300'000, true).placed_pct == 0.0);
    // PSXR 6a0404748's input (the pacer's quick average for the switch): the same game is
    // placed much of the time. Kept as the reason for the window.
    {
        FrameGenPacer pacer;
        int score = 0, placed = 0, frames = 0;
        Jitter jit;
        for (int r = 0; r < 1800; r += 2) {
            // On the boundary: each frame seen at its refresh or the next, as the jitter falls.
            const int64_t now = static_cast<int64_t>(1e9 + r * (1e9 / 120.0)) +
                                (jit.Next(1'000'000) > 0 ? static_cast<int64_t>(1e9 / 120.0) : 0);
            pacer.OnGameFrame(now, 1, 120.0f);
            const double fps = 1e9 / static_cast<double>(pacer.interval_ns);
            const bool uneven = !EvenCadence(fps, OutputHz(1, fps, 120), 120, 0.12);
            score = std::clamp(score + (uneven ? 1 : -1), -30, 30);
            frames++;
            placed += score >= 20 ? 1 : 0;
        }
        std::printf("frame gen: the quick average called 60 -> 120 on a boundary uneven %d of %d "
                    "game frames\n", placed, frames);
        CHECK(placed * 3 >= frames); // what the window fixes
    }

    g_name = "Frame Generation: uneven cadences placed beat the pacer";
    struct Case {
        double fps;
        float hz;
        uint32_t mode;
        double out;
    };
    const Case cases[] = {
        {60, 90.0f, 4, 90},      // 60 -> 90
        {59.8261, 90.0f, 1, 90}, // 2x at 90 Hz
        {30, 120.0f, 2, 120},    // 3x at 120 Hz: one a refresh
        {29.9, 120.0f, 2, 120},
        {50, 120.0f, 5, 120}, // PAL 50 -> 120
        {25, 120.0f, 3, 60},  // PAL 25 -> 60 at 120 Hz: every other refresh
        {50, 90.0f, 4, 90},   // PAL 50 -> 90 (PSXR)
    };
    for (const Case& c : cases) {
        for (const int64_t jitter : {int64_t{0}, int64_t{300'000}}) {
            const FrameGenRun placed = RunFrameGen(c.fps, c.hz, c.mode, c.out, 0.37, jitter, true);
            const FrameGenRun pacer = RunFrameGen(c.fps, c.hz, c.mode, c.out, 0.37, jitter, false);
            const FrameGenRun tie = RunFrameGen(c.fps, c.hz, c.mode, c.out, 0.0, jitter, true);
            const FrameGenRun tie_pacer =
                RunFrameGen(c.fps, c.hz, c.mode, c.out, 0.0, jitter, false);
            std::printf("frame gen %.4g fps at %.0f Hz, jitter %lld: placed %.1f%% bad (%.1f%% "
                        "placed), the pacer %.1f%%; on the boundary placed %.1f%%, the pacer "
                        "%.1f%%\n",
                        c.fps, static_cast<double>(c.hz), static_cast<long long>(jitter),
                        placed.bad_pct, placed.placed_pct, pacer.bad_pct, tie.bad_pct,
                        tie_pacer.bad_pct);
            CHECK(placed.placed_pct > 99.0);
            CHECK(placed.bad_pct <= 1.0);
            CHECK(pacer.bad_pct >= 15.0);
            CHECK(tie.bad_pct <= 20.0);
            CHECK(tie.bad_pct * 2.0 <= tie_pacer.bad_pct);
        }
    }

    // PSXR: Refresh() is called once a FrameLoop pass, and the XR thread can miss a refresh
    // (xrWaitFrame skips it; the Frame's log counts them). Picked by time (Azahar's) the show
    // refreshes stay where the clock puts them; counted calls (PSXR's 6a0404748) shift by one at
    // each miss. Both cost about one uneven step a miss here (the missed refresh itself): by time
    // is kept for the clock, not for a measured gain.
    g_name = "PSXR: a missed refresh keeps placed frames on the show refreshes";
    for (const int64_t jitter : {int64_t{0}, int64_t{300'000}}) {
        const FrameGenRun by_time =
            RunFrameGen(25, 120.0f, 3, 60, 0.37, jitter, true, true, 15, 97, false);
        const FrameGenRun by_count =
            RunFrameGen(25, 120.0f, 3, 60, 0.37, jitter, true, true, 15, 97, true);
        std::printf("frame gen 25 -> 60 at 120 Hz, a refresh missed every 97, jitter %lld: by time "
                    "%.1f%% bad, by count %.1f%%\n",
                    static_cast<long long>(jitter), by_time.bad_pct, by_count.bad_pct);
        CHECK(by_time.placed_pct > 99.0);
        CHECK(by_time.bad_pct <= 5.0);
        CHECK(by_count.placed_pct > 99.0);
        CHECK(by_time.bad_pct <= by_count.bad_pct + 1.0);
    }
}

} // namespace

int main() {
    Placement();
    FrameGenWholePath();
    PacerAndPaths();
    Import();
    StandIn();
    std::printf("frame_gen_logic_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
