// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR foveation: Azahar VR's tests of the shading rate image (src/tests/frame_xr/foveation.cpp,
// src/tests/video_core/foveation_low_rings.cpp), ported from Catch2 to PSXR's checks. Changed: the
// menu's level runs without eye tracking (owner, 2026-12-09: fixed where there is no gaze); only
// a device without variable-rate shading turns it off. Left out: IsEyePicture and the 3DS
// picture's tangents (Azahar's own picture). Added (PSXR): two eyes in one target, each eye's
// centre on the screen and in a tracked frame, the smoothing, the menu rows.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "vr/foveation/foveation_rings.h"
#include "vr/foveation/foveation_rows.h"
#include "vr/foveation/foveation_state.h"
#include "vr/menu/menu_settings.h"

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

bool Near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

namespace F = PSXR::VR::Foveation;

template <typename T>
long Count(const std::vector<T>& v, T x) {
    return static_cast<long>(std::count(v.begin(), v.end(), x));
}

void SwitchLevel() {
    g_name = "the level of the switch";
    CHECK(F::LevelFromText(nullptr) == 0);
    CHECK(F::LevelFromText("") == 0);
    CHECK(F::LevelFromText("0") == 0);
    CHECK(F::LevelFromText("1") == 1);
    CHECK(F::LevelFromText("2") == 2);
    CHECK(F::LevelFromText("3") == 3);
    CHECK(F::LevelFromText("7") == 3);
    CHECK(F::LevelFromText("abc") == 0);
}

void EffectiveLevel() {
    g_name = "effective level: the device decides, not eye tracking";
    CHECK(F::EffectiveParams(0, true, 40, 70, 2, 4).level == 0);
    CHECK(F::EffectiveParams(2, true, 40, 70, 2, 4).level == 2);
    CHECK(F::EffectiveParams(3, true, 40, 70, 2, 4).level == 3);
    CHECK(F::EffectiveParams(9, true, 40, 70, 2, 4).level == 3);
    // Azahar: without eye tracking the menu's level stayed off. PSXR: it runs, fixed in the
    // centre; only a device that can't foveate is Off.
    CHECK(F::EffectiveParams(2, false, 40, 70, 2, 4).level == 0);
    CHECK(F::EffectiveParams(3, false, 25, 55, 1, 3).level == 0);

    // Custom ring params: level 3 is High, custom radii and rates apply.
    const auto p = F::EffectiveParams(3, true, 25, 55, 1, 3);
    CHECK(p.level == 3);
    CHECK(p.inner_pct == 25);
    CHECK(p.middle_pct == 55);
    CHECK(p.middle_rate == 1);
    CHECK(p.outer_rate == 3);
    CHECK(F::RateForDistance(p, 0.20f) == F::kRate1x1);
    CHECK(F::RateForDistance(p, 0.40f) == F::kRate1x2);
    CHECK(F::RateForDistance(p, 0.80f) == F::kRate2x4);
    // Held within the rows' ranges.
    const auto held = F::EffectiveParams(2, true, 1, 200, 9, 9);
    CHECK(held.inner_pct == F::kMinInnerPct && held.middle_pct == F::kMaxMiddlePct);
    CHECK(held.middle_rate == F::kMaxRateIndex && held.outer_rate == F::kMaxRateIndex);
    // Low < Medium < High in aggressiveness.
    const auto low = F::PresetParams(1);
    const auto med = F::PresetParams(2);
    const auto hi = F::PresetParams(3);
    CHECK(hi.inner_pct < med.inner_pct);
    CHECK(med.inner_pct < low.inner_pct);
    CHECK(hi.middle_pct < med.middle_pct);
    CHECK(med.middle_pct < low.middle_pct);
    CHECK(low.middle_rate == 1);
    CHECK(low.outer_rate == 2);
}

void LowRings() {
    g_name = "a Low with Medium's rings gets its own, nothing else changes";
    const auto low = F::LowRings(1, 40, 70, 2, 4);
    CHECK(low.has_value());
    CHECK(low && low->inner_pct == 55 && low->middle_pct == 85);
    CHECK(low && low->middle_rate == 1 && low->outer_rate == 2);
    for (const std::uint32_t level : {0u, 2u, 3u}) {
        CHECK(!F::LowRings(level, 40, 70, 2, 4));
    }
    CHECK(!F::LowRings(1, 55, 85, 1, 2));
    CHECK(!F::LowRings(1, 41, 70, 2, 4)); // set by hand
    // PSXR: EffectiveParams applies it (Azahar did in QtConfig).
    CHECK(F::EffectiveParams(1, true, 40, 70, 2, 4) == F::PresetParams(1));
}

void FullRateCentre() {
    g_name = "the rate image has a full rate centre";
    for (int level : {1, 2, 3}) {
        const auto img = F::MakeRateImage(level, 2400, 1440, 16);
        const std::uint32_t w = 150, h = 90;
        CHECK(img.size() == w * h);
        CHECK(img[(h / 2) * w + w / 2] == F::kRate1x1);
        CHECK(img[0] == (level == 1 ? F::kRate2x2 : F::kRate4x4));
    }
    // Level 2 and 3 have a middle ring of 2x2; level 3 has more 4x4 than level 2; level 1 has no
    // 4x4; off is all 1x1.
    const auto l2 = F::MakeRateImage(2, 2400, 1440, 16);
    const auto l3 = F::MakeRateImage(3, 2400, 1440, 16);
    CHECK(Count(l2, F::kRate2x2) > 0);
    CHECK(Count(l3, F::kRate2x2) > 0);
    CHECK(Count(l3, F::kRate4x4) > Count(l2, F::kRate4x4));
    const auto l1 = F::MakeRateImage(1, 2400, 1440, 16);
    CHECK(Count(l1, F::kRate4x4) == 0);
    const auto l0 = F::MakeRateImage(0, 2400, 1440, 16);
    CHECK(Count(l0, F::kRate1x1) == static_cast<long>(l0.size()));
}

void PaddedSurface() {
    g_name = "padded surface centres on active draw rect";
    // 256 x 512 at 6x = 1536 x 3072, with active 240 x 400 eye picture (1440 x 2400) at y = 0..2400
    const auto img = F::MakeRateImage(2, 1536, 3072, 16, 0.5f, 0.5f, 0, 0, 1440, 2400);
    const std::uint32_t w = 96, h = 192;
    CHECK(img.size() == w * h);
    CHECK(img[75 * w + 45] == F::kRate1x1);
    CHECK(img[181 * w + 45] == F::kRate4x4);
}

void FollowsGaze() {
    g_name = "the full rate centre follows the gaze";
    const auto img = F::MakeRateImage(2, 2400, 1440, 16, 0.25f, 0.75f);
    const std::uint32_t w = 150, h = 90;
    CHECK(img[(h / 4) * w + (3 * w / 4)] == F::kRate1x1);
    CHECK(img[(3 * h / 4) * w + (w / 4)] != F::kRate1x1);
}

void TwoEyes() {
    g_name = "two eyes in one target (PS2 packed stereo)";
    // 2560 x 896: the left eye's picture in the left half, the right's in the right half.
    F::EyeArea eyes[2];
    eyes[0] = {0, 0, 1280, 896, 0.5f, 0.5f};
    eyes[1] = {1280, 0, 1280, 896, 0.25f, 0.5f};
    const auto img = F::MakeRateImageEyes(F::PresetParams(3), 2560, 896, 8, eyes, 2);
    const std::uint32_t w = 320;
    const auto at = [&](float px, float py) {
        return img[static_cast<std::uint32_t>(py / 8) * w + static_cast<std::uint32_t>(px / 8)];
    };
    CHECK(at(640, 448) == F::kRate1x1);          // the left eye's centre
    CHECK(at(1280 + 320, 448) == F::kRate1x1);   // the right eye's, a quarter across its half
    CHECK(at(1280 + 1000, 448) == F::kRate4x4);  // far right
    CHECK(at(4, 4) == F::kRate4x4);              // a corner
    const auto off = F::MakeRateImageEyes(F::PresetParams(0), 2560, 896, 8, eyes, 2);
    CHECK(Count(off, F::kRate1x1) == static_cast<long>(off.size()));
    const auto none = F::MakeRateImageEyes(F::PresetParams(3), 2560, 896, 8, eyes, 0);
    CHECK(Count(none, F::kRate1x1) == static_cast<long>(none.size()));
}

void ScreenPoint() {
    g_name = "each eye's centre on the screen";
    // A 2 x 1.5 m screen 2 m ahead, facing the head (OpenXR's quad faces +Z).
    const F::Vec3 screen{0, 0, -2};
    const F::Quat facing{};
    float u = 0, v = 0;
    CHECK(F::QuadPoint({0, 0, 0}, {0, 0, -1}, screen, facing, 2.0f, 1.5f, u, v));
    CHECK(Near(u, 0.5f) && Near(v, 0.5f));
    // Looking at the screen's top right corner.
    CHECK(F::QuadPoint({0, 0, 0}, {1, 0.75f, -2}, screen, facing, 2.0f, 1.5f, u, v));
    CHECK(Near(u, 1.0f) && Near(v, 0.0f));
    // The left eye, 32 mm left, looking straight ahead: a little left of the middle.
    CHECK(F::QuadPoint({-0.032f, 0, 0}, {0, 0, -1}, screen, facing, 2.0f, 1.5f, u, v));
    CHECK(Near(u, 0.5f - 0.016f));
    // Behind the eyes: nothing.
    CHECK(!F::QuadPoint({0, 0, 0}, {0, 0, 1}, screen, facing, 2.0f, 1.5f, u, v));
    // A screen turned 90 degrees to the left (about +Y), 2 m to the left.
    const float s = std::sqrt(0.5f);
    CHECK(F::QuadPoint({0, 0, 0}, {-1, 0, 0}, {-2, 0, 0}, {0, s, 0, s}, 2.0f, 1.5f, u, v));
    CHECK(Near(u, 0.5f) && Near(v, 0.5f));
}

void TrackedPoint() {
    g_name = "each eye's centre in a tracked frame";
    const float sym[4] = {1, 1, 1, 1};
    float u = 0, v = 0;
    CHECK(F::ProjectionPoint({0, 0, -1}, sym, u, v));
    CHECK(Near(u, 0.5f) && Near(v, 0.5f));
    CHECK(F::ProjectionPoint({0.5f, 0.5f, -1}, sym, u, v));
    CHECK(Near(u, 0.75f) && Near(v, 0.25f));
    // An eye's asymmetric field of view (the nose side narrower): ahead is off the middle.
    const float left_eye[4] = {1.2f, 0.8f, 1.0f, 1.0f};
    CHECK(F::ProjectionPoint({0, 0, -1}, left_eye, u, v));
    CHECK(Near(u, 0.6f));
    CHECK(!F::ProjectionPoint({0, 0, 1}, sym, u, v));
    // A rotation: the head turned 90 degrees left sees -X as ahead.
    const float s = std::sqrt(0.5f);
    const F::Vec3 r = F::Rotate({0, s, 0, s}, {0, 0, -1});
    CHECK(Near(r.x, -1.0f) && Near(r.z, 0.0f));
    const F::Vec3 back = F::Rotate(F::Conjugate({0, s, 0, s}), r);
    CHECK(Near(back.z, -1.0f));
}

void Smoothing() {
    g_name = "Azahar's smoothing";
    F::Smoother sm;
    float u = 0.2f, v = 0.2f;
    sm.Step(u, v, 0);
    CHECK(Near(u, 0.2f)); // the first is taken as it is
    u = 0.6f;
    v = 0.2f;
    sm.Step(u, v, 0);
    CHECK(Near(u, 0.4f)); // half kept
    float ru = 0.9f, rv = 0.9f;
    sm.Step(ru, rv, 1);
    CHECK(Near(ru, 0.9f)); // each eye its own
    u = 3.0f;
    v = -3.0f;
    sm.Reset();
    sm.Step(u, v, 0);
    CHECK(Near(u, 1.1f) && Near(v, -0.1f)); // held near the picture
}

void Answer() {
    g_name = "the shared answer";
    CHECK(F::Latest().serial == 0);
    F::Answer a;
    a.params = F::PresetParams(3);
    a.u[1] = 0.3f;
    F::Publish(a);
    F::Publish(a);
    const F::Answer got = F::Latest();
    CHECK(got.serial == 2);
    CHECK(got.params.level == 3 && Near(got.u[1], 0.3f));
    F::SetDeviceCanFoveate(true);
    CHECK(F::DeviceCanFoveate());
    F::SetDeviceCanFoveate(false);
    CHECK(!F::DeviceCanFoveate());
}

// A store in memory for the rows.
void Rows() {
    using namespace PSXR::VR::UI;
    g_name = "the menu rows";
    const auto& rows = GetSettingRows();
    int at_fov = -1, at_shader = -1;
    for (std::size_t i = 0; i < rows.size(); i++) {
        if (rows[i].id == SettingId::FoveatedRendering) {
            at_fov = static_cast<int>(i);
        }
        if (rows[i].id == SettingId::Shader) {
            at_shader = static_cast<int>(i);
        }
    }
    CHECK(at_fov >= 0 && at_shader == at_fov + 5); // Azahar's order: the four rings, then Shader
    const SettingRow& level = GetSettingRow(SettingId::FoveatedRendering);
    CHECK(level.label == "Foveated Rendering");
    CHECK(level.tooltip == "Lowers resolution outside where you look to save GPU time.");
    CHECK(level.options.size() == 4 && level.options[3].label == "High");
    CHECK(GetSettingRow(SettingId::FoveationInnerRing).label == "Inner Ring Size");
    CHECK(GetSettingRow(SettingId::FoveationInnerRing).tooltip ==
          "Full resolution area around where you look.");
    CHECK(GetSettingRow(SettingId::FoveationMiddleRing).label == "Middle Ring Size");
    CHECK(GetSettingRow(SettingId::FoveationMiddleRing).tooltip ==
          "Outer edge of the middle ring. Everything beyond uses the outer resolution.");
    CHECK(GetSettingRow(SettingId::FoveationMiddleRate).label == "Middle Ring Resolution");
    CHECK(GetSettingRow(SettingId::FoveationMiddleRate).tooltip ==
          "Detail in the middle ring. Lower fractions save more GPU time.");
    CHECK(GetSettingRow(SettingId::FoveationOuterRate).label == "Outer Ring Resolution");
    CHECK(GetSettingRow(SettingId::FoveationOuterRate).tooltip ==
          "Detail past the middle ring. Lower fractions save more GPU time.");
    CHECK(GetSettingRow(SettingId::FoveationOuterRate).options[4].label == "1/16");

    SettingState st;
    st.console = Console::PS2;
    st.has_game = true;
    st.Set(SettingId::FoveatedRendering, 0);
    CHECK(IsShown(level, st));
    CHECK(!IsShown(GetSettingRow(SettingId::FoveationInnerRing), st)); // rings only while on
    st.Set(SettingId::FoveatedRendering, 3);
    CHECK(IsShown(GetSettingRow(SettingId::FoveationInnerRing), st));
    st.can_foveate = false;
    CHECK(GetLock(level, st) == Lock::CannotFoveate);
    CHECK(ExplainLock(Lock::CannotFoveate) == "This VR runtime or GPU cannot foveate.");
    st.can_foveate = true;
    CHECK(GetLock(level, st) == Lock::None);
    st.console = Console::PS1;
    CHECK(!IsShown(level, st)); // PS2 only until the PS1 and PSP cores answer

    // The ring rows show what the cores get at the default level (Low's rings on the Frame).
    {
        PSXR::VR::MemorySettingsStore empty;
        const F::Params got = F::ReadParams(empty, "", true);
        CHECK(got.level == F::kLevelDefault);
        CHECK(GetSettingRow(SettingId::FoveationInnerRing).default_value == got.inner_pct || got.level == 0);
        CHECK(GetSettingRow(SettingId::FoveationMiddleRing).default_value == got.middle_pct || got.level == 0);
        CHECK(GetSettingRow(SettingId::FoveationMiddleRate).default_value == got.middle_rate || got.level == 0);
        CHECK(GetSettingRow(SettingId::FoveationOuterRate).default_value == got.outer_rate || got.level == 0);
        CHECK(F::kRingDefaults == F::PresetParams(F::kLevelDefault > 0 ? F::kLevelDefault : 2));
    }
    // Picking a level brings its rings, in the same scope; the cores get them.
    PSXR::VR::MemorySettingsStore store;
    WriteSetting(store, SettingId::FoveatedRendering, 3, Scope::PerGame, "SLUS-21207");
    const F::Params high = F::ReadParams(store, "SLUS-21207", true);
    CHECK(high == F::PresetParams(3));
    CHECK(F::ReadParams(store, "", true).level == F::kLevelDefault); // the global value untouched
    WriteSetting(store, SettingId::FoveationInnerRing, 30, Scope::PerGame, "SLUS-21207");
    CHECK(F::ReadParams(store, "SLUS-21207", true).inner_pct == 30);
    CHECK(F::ReadParams(store, "SLUS-21207", false).level == 0); // no VRS: Off
}

} // namespace

int main() {
    unsetenv(F::kSwitch); // the switch would override the levels checked here
    SwitchLevel();
    EffectiveLevel();
    LowRings();
    FullRateCentre();
    PaddedSurface();
    FollowsGaze();
    TwoEyes();
    ScreenPoint();
    TrackedPoint();
    Smoothing();
    Answer();
    Rows();
    std::printf("foveation_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
