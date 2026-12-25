// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR diorama: Azahar VR src/tests/frame_xr/diorama_renderer_tests.cpp (fix/super-res-stabilise
// db2951904), its cases unchanged but for: Catch2 replaced by the few macros below (PSXR's tests
// have no Catch2); the ScreenPoint comparison dropped (PSXR has no proj_screen.h: the flat case is
// checked against the plane instead); the PathChoice case dropped (Azahar's projection path
// chooser; PSXR's Diorama always has its own projection layer). Then PSXR's own cases: the depth
// sign at the core's hand-over, the settings as Config, the core's `<prefix>_has_3d`, the menu's
// rows and locks.

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "common/diorama_layers.h"
#include "common/dynamic_depth_router.h"
#include "vr/diorama/diorama_renderer.h"
#include "vr/diorama/diorama_settings.h"
#include "vr/menu/menu_settings.h"
#include "vr/settings_keys.h"

namespace {

int g_failed = 0;
int g_checks = 0;
const char* g_case = "";

struct Approx {
    explicit Approx(float v) : value(v) {}
    Approx& margin(float m) {
        eps = m;
        return *this;
    }
    float value;
    float eps = 1e-5f;
};
bool operator==(float a, const Approx& b) {
    const float tol = std::max(b.eps, 1e-5f * std::max(std::fabs(a), std::fabs(b.value)) * 100.0f);
    return std::fabs(a - b.value) <= tol;
}

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, g_case, #cond);      \
            g_failed++;                                                                            \
        }                                                                                          \
    } while (0)
#define CHECK_FALSE(cond) CHECK(!(cond))
#define REQUIRE(cond)                                                                              \
    do {                                                                                           \
        CHECK(cond);                                                                               \
        if (!(cond)) {                                                                             \
            return;                                                                                \
        }                                                                                          \
    } while (0)
#define TEST_CASE(name, tags) void name()

using namespace Common::Diorama;
using namespace PSXR::VR::Vis;

// ---- Azahar's cases ----

TEST_CASE(CurvedPointConcentric, "[frame_xr][diorama]") {
    g_case = "Diorama: CurvedDioramaPoint matches the flat plane at radius 0 and stays concentric";
    constexpr float width = 2.0f;
    constexpr float height = 1.2f;

    for (const float radius : {0.0f, 1.5f, 3.0f}) {
        for (const float u : {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f}) {
            for (const float v : {-1.0f, 0.0f, 1.0f}) {
                const auto p0 = CurvedDioramaPoint(u, v, width, height, radius, 0.0f);
                if (radius == 0.0f) {
                    CHECK(p0[0] == Approx(u * width * 0.5f).margin(1e-5f));
                    CHECK(p0[1] == Approx(v * height * 0.5f).margin(1e-5f));
                    CHECK(p0[2] == Approx(0.0f).margin(1e-5f));
                }

                // Deeper layers (z < 0) sit strictly farther behind the front plane
                const auto p_back = CurvedDioramaPoint(u, v, width, height, radius, -0.15f);
                if (radius == 0.0f) {
                    CHECK(p_back[2] == Approx(-0.15f));
                } else {
                    // Radial distance from cylinder center (0, y, radius) increases by |z_off|
                    const float d0 = std::hypot(p0[0], radius - p0[2]);
                    const float db = std::hypot(p_back[0], radius - p_back[2]);
                    CHECK(db - d0 == Approx(0.15f).margin(1e-4f));
                }
            }
        }
    }
}

TEST_CASE(SpanAndOffsets, "[frame_xr][diorama]") {
    g_case = "Diorama: ComputeSpanMeters and LayerZOffsetMeters respect comfort caps and invert";
    CHECK(ComputeSpanMeters(0, 2.0f, 2.0f) == 0.0f);
    const float s1 = ComputeSpanMeters(1, 2.0f, 2.0f);
    const float s2 = ComputeSpanMeters(2, 2.0f, 2.0f);
    const float s3 = ComputeSpanMeters(3, 2.0f, 2.0f);
    const float s4 = ComputeSpanMeters(4, 2.0f, 2.0f);
    const float s5 = ComputeSpanMeters(5, 2.0f, 2.0f);
    const float s6 = ComputeSpanMeters(6, 2.0f, 2.0f);
    CHECK(s1 > 0.0f);
    CHECK(s2 > s1);
    CHECK(s3 > s2);
    CHECK(s4 > s3);
    CHECK(s5 > s4);
    CHECK(s6 > s5);
    // Upper levels stretch noticeably deeper than linear 0.04 * level * width
    CHECK(s6 > 2.0f * s3);
    // Comfort cap never exceeds 60% of viewing distance
    CHECK(ComputeSpanMeters(6, 10.0f, 1.0f) <= 0.601f);

    Config cfg{};
    cfg.depth_level = 3;
    LayerView hud{};
    hud.depth_norm = 0.0f;
    hud.layer_id = 5;
    LayerView bg{};
    bg.depth_norm = 1.0f;
    bg.layer_id = 0;

    CHECK(LayerZOffsetMeters(hud, cfg, s3) == Approx(0.0f));
    CHECK(LayerZOffsetMeters(bg, cfg, s3) == Approx(-s3));

    cfg.invert_depth = true;
    CHECK(LayerZOffsetMeters(hud, cfg, s3) == Approx(s3));
    CHECK(LayerZOffsetMeters(bg, cfg, s3) == Approx(0.0f));
}

TEST_CASE(MailboxPublish, "[frame_xr][diorama]") {
    g_case = "Diorama: Mailbox publishes, swizzles BGRA, and snapshots cleanly";
    Mailbox box;
    CHECK_FALSE(box.HasFrame());

    std::vector<uint32_t> px_bgra(16, 0xFF112233u); // B=0x33, G=0x22, R=0x11, A=0xFF
    StackView sv{};
    sv.width = 4;
    sv.height = 4;
    sv.count = 2;
    sv.layers[0] = {px_bgra.data(), 4, 4, 4, true, 1.0f, 0, true, false, false};
    sv.layers[1] = {px_bgra.data(), 4, 4, 4, false, 0.0f, 1, false, true, false};

    box.Publish(sv);
    REQUIRE(box.HasFrame());

    OwnedStack snap{};
    REQUIRE(box.Snapshot(snap));
    CHECK(snap.width == 4u);
    CHECK(snap.height == 4u);
    CHECK(snap.count == 2u);
    CHECK(snap.layers[0].pixels[0] == 0xFF332211u); // swizzled BGRA -> RGBA
    CHECK(snap.layers[1].pixels[0] == 0xFF112233u); // untouched RGBA

    box.Clear();
    CHECK_FALSE(box.HasFrame());
}

TEST_CASE(SkipAndSlices, "[frame_xr][diorama]") {
    g_case = "Diorama: See-Through Sky skips backdrop and Slices scales GPU instance count";
    OwnedLayer backdrop{};
    backdrop.is_backdrop = true;
    OwnedLayer sprites{};
    sprites.is_sprite = true;
    OwnedLayer hud{};
    hud.is_hud = true;

    Config cfg{};
    cfg.see_through_sky = true;
    cfg.volume = VolumeMode::Slices;
    cfg.slice_count = 4;

    CHECK(DioramaSkipLayer(backdrop, cfg));
    CHECK_FALSE(DioramaSkipLayer(sprites, cfg));
    CHECK(DioramaInstanceCount(sprites, cfg) == 5u);
    CHECK(DioramaInstanceCount(hud, cfg) == 1u);
    CHECK(DioramaInstanceCount(backdrop, cfg) == 1u);
    OwnedLayer map{}; // a scene layer: one plane (slices double its edges)
    CHECK(DioramaInstanceCount(map, cfg) == 1u);
}

TEST_CASE(ExtrudedWalls, "[frame_xr][diorama]") {
    g_case = "Diorama: BuildExtrudedWallVertices generates 4 walls for an isolated opaque pixel";
    OwnedLayer layer{};
    layer.pixels.assign(9, 0u);
    layer.pixels[4] = 0xFF88CCFFu; // center pixel of 3x3 grid

    const auto verts = BuildExtrudedWallVertices(layer, 3, 3, 1.0f, 1.0f, 0.0f, -0.05f, 0.01f, 2);
    // 4 boundary edges * 6 vertices per quad = 24 vertices
    REQUIRE(verts.size() == 24u);
    for (const auto& v : verts) {
        CHECK(v.layer == 2.0f);
        CHECK((v.z == Approx(-0.05f) || v.z == Approx(-0.06f)));
    }
}

TEST_CASE(RouterRoles, "[frame_xr][diorama]") {
    g_case = "Phase 3: DynamicDepthRouter classifies HUD, DeepScene, Y-Sort sprites, and hysteresis";
    OwnedStack stack{};
    stack.width = 40;
    stack.height = 40;
    stack.count = 3;

    // Layer 0: dense full-frame playfield
    stack.layers[0].pixels.assign(1600, 0xFF336699u);
    stack.layers[0].layer_id = 0;
    stack.layers[0].depth_norm = 0.8f;

    // Layer 1: sprite near bottom of screen (high bottom_y -> steps closer in TopDownYSort)
    stack.layers[1].pixels.assign(1600, 0u);
    for (uint32_t y = 32; y < 38; ++y) {
        for (uint32_t x = 18; x < 24; ++x) {
            stack.layers[1].pixels[y * 40 + x] = 0xFF22CC44u;
        }
    }
    stack.layers[1].is_sprite = true;
    stack.layers[1].layer_id = 1;
    stack.layers[1].depth_norm = 0.4f;

    // Layer 2: sparse HUD scattered in top-left and bottom-right corners (high sparsity)
    stack.layers[2].pixels.assign(1600, 0u);
    for (uint32_t y = 1; y < 4; ++y) {
        for (uint32_t x = 1; x < 5; ++x) {
            stack.layers[2].pixels[y * 40 + x] = 0xFFFFFFFFu;
        }
    }
    for (uint32_t y = 36; y < 39; ++y) {
        for (uint32_t x = 34; x < 39; ++x) {
            stack.layers[2].pixels[y * 40 + x] = 0xFFFFFFFFu;
        }
    }
    stack.layers[2].layer_id = 2;
    stack.layers[2].depth_norm = 0.2f;

    DynamicDepthRouter router;
    const auto b_low = router.Update(stack, AutoDepthMode::TopDownYSort);
    CHECK(router.RoleOf(0) == LayerRole::DeepScene);
    CHECK(router.RoleOf(1) == LayerRole::ActorSprite);
    CHECK(router.RoleOf(2) == LayerRole::HudOverlay);
    CHECK(b_low[0] > 0.0f); // dense playfield pushed deeper
    CHECK(b_low[2] < 0.0f); // sparse HUD pulled closer
    // The sprite stays on the playfield behind it: same push, wherever it is on screen
    CHECK(b_low[1] == b_low[0]);

    stack.layers[1].pixels.assign(1600, 0u);
    for (uint32_t y = 2; y < 8; ++y) {
        for (uint32_t x = 18; x < 24; ++x) {
            stack.layers[1].pixels[y * 40 + x] = 0xFF22CC44u;
        }
    }
    DynamicDepthRouter router_top;
    const auto b_high = router_top.Update(stack, AutoDepthMode::TopDownYSort);
    CHECK(b_high[1] == b_high[0]);
}

TEST_CASE(SceneIsNoHud, "[psxr][diorama]") {
    g_case = "PSXR: By Role pulls only the layer the core marks as the HUD";
    OwnedStack stack{};
    stack.width = 40;
    stack.height = 40;
    stack.count = 3;
    // A wall at both sides of a hole, somebody on it, the HUD: the same picture, other marks.
    for (uint32_t i = 0; i < 3; i++) {
        stack.layers[i].layer_id = i;
        stack.layers[i].depth_norm = 0.5f - 0.2f * static_cast<float>(i);
        stack.layers[i].pixels.assign(1600, 0u);
        for (uint32_t y = 0; y < 40; ++y) {
            stack.layers[i].pixels[y * 40 + 1] = stack.layers[i].pixels[y * 40 + 38] = 0xFF336699u;
        }
    }
    stack.layers[1].is_sprite = true;
    stack.layers[2].is_hud = true;
    DynamicDepthRouter router;
    auto bias = router.Update(stack, AutoDepthMode::Dynamic);
    CHECK(bias[0] < 0.0f); // the router alone
    CHECK(bias[1] < 0.0f);
    const float hud = bias[2];
    PSXR::VR::Diorama::KeepSceneBack(stack, bias);
    CHECK(bias[0] == 0.0f);
    CHECK(bias[1] == 0.0f);
    CHECK(hud < 0.0f);
    CHECK(bias[2] == hud);
}

TEST_CASE(WindowBox, "[diorama]") {
    g_case = "Diorama window box: every layer fills the screen's frame from the middle";
    const float d = 1.5f;
    CHECK(DioramaWindowScale(0.0f, d) == Approx(1.0f));
    // 0.3 m behind the screen: 1.2x as big, so it spans the same angle.
    CHECK(DioramaWindowScale(-0.3f, d) == Approx(1.2f));
    // In front (Invert Depth): smaller.
    CHECK(DioramaWindowScale(0.3f, d) == Approx(0.8f));
    // No distance yet: unscaled.
    CHECK(DioramaWindowScale(-0.3f, 0.0f) == Approx(1.0f));
}

TEST_CASE(ShadowCasters, "[diorama]") {
    g_case = "Diorama shadows: casters and flag bits";
    Common::Diorama::OwnedStack stack{};
    // 0 backdrop (far), 1 and 2 scenery, 3 HUD
    stack.layers[0].depth_norm = 1.0f;
    stack.layers[0].is_backdrop = true;
    stack.layers[1].depth_norm = 0.6f;
    stack.layers[2].depth_norm = 0.2f;
    stack.layers[3].depth_norm = 0.0f;
    stack.layers[3].is_hud = true;
    Common::Diorama::Config cfg{};
    CHECK(DioramaShadowCasters(stack, 4, 0, cfg) == 0u); // Off
    cfg.shadow_mode = 1;
    CHECK(DioramaShadowCasters(stack, 4, 0, cfg) == 0b0110u); // scenery onto the sky
    CHECK(DioramaShadowCasters(stack, 4, 1, cfg) == 0b0100u);
    CHECK(DioramaShadowCasters(stack, 4, 2, cfg) == 0u); // nothing in front
    CHECK(DioramaShadowCasters(stack, 4, 3, cfg) == 0u); // the HUD gets none
    cfg.see_through_sky = true;
    CHECK(DioramaShadowCasters(stack, 4, 0, cfg) == 0u); // a skipped backdrop

    const uint32_t f = PackDioramaFlags(3, 5, 8, 0b10100101u, 2);
    CHECK((f & 15u) == 3u);
    CHECK(((f >> 4) & 7u) == 5u);
    CHECK(((f >> 7) & 15u) == 8u);
    CHECK(((f >> 11) & 255u) == 0b10100101u);
    CHECK(((f >> 19) & 3u) == 2u);
    CHECK(f < (1u << 24)); // exact in the float it travels in
    CHECK(static_cast<uint32_t>(static_cast<float>(f)) == f);
}

// ---- PSXR's cases ----

TEST_CASE(FillHiddenReference, "[psxr][diorama]") {
    g_case = "PSXR: FillHidden (Azahar's, the CPU reference for fill_hidden.comp) fills a covered "
             "gap from the nearest pixel, left on a tie, and leaves the rest";
    OwnedStack st{};
    st.width = 32;
    st.height = 1;
    st.count = 2;
    // Back plane: opaque at 0..9 and 20..31, a hole 10..19 where the front covers it.
    st.layers[0].pixels.assign(32, 0u);
    for (uint32_t x = 0; x < 32; x++) {
        if (x < 10 || x >= 20) {
            st.layers[0].pixels[x] = 0xFF000000u | (x < 10 ? 0x11u : 0x22u);
        }
    }
    st.layers[0].depth_norm = 0.8f;
    st.layers[1].pixels.assign(32, 0u);
    for (uint32_t x = 10; x < 20; x++) {
        st.layers[1].pixels[x] = 0xFFFFFFFFu;
    }
    st.layers[1].depth_norm = 0.2f;
    Mailbox::FillHidden(st);
    CHECK(st.layers[0].pixels[10] == 0xFF000011u);
    CHECK(st.layers[0].pixels[14] == 0xFF000011u); // 5 from the left, 6 from the right
    CHECK(st.layers[0].pixels[15] == 0xFF000022u); // 6 from the left, 5 from the right
    CHECK(st.layers[0].pixels[19] == 0xFF000022u);
    CHECK(st.layers[1].pixels[0] == 0u); // the front one has nothing nearer
}

TEST_CASE(SettingsAsConfig, "[psxr][diorama]") {
    g_case = "PSXR: the settings as Azahar's Config, per game, and when the Diorama is chosen";
    PSXR::VR::MemorySettingsStore store;
    using namespace PSXR::VR;
    Config c = Diorama::ReadConfig(store, "");
    CHECK(c.depth_level == 0u);
    CHECK(c.style == StereoStyle::FlatStereo);
    CHECK(c.volume == VolumeMode::Extruded); // Azahar's default
    CHECK(c.shadow_mode == 0u);
    CHECK(c.auto_depth == AutoDepthMode::Off);
    CHECK_FALSE(c.invert_depth);
    CHECK_FALSE(Diorama::LayersShown(c));

    store.Set(Keys::kLayerSeparation, int64_t{3});
    store.Set(Keys::kThreeDDepth, int64_t{0});
    c = Diorama::ReadConfig(store, "");
    CHECK(c.depth_level == 3u); // 3D Depth is the 3D games': no say in the layers
    store.Set(Keys::kStereoStyle, int64_t{Keys::kStereoStyleDiorama});
    store.Set(Keys::kLayerThickness, int64_t{1});
    store.Set(Keys::kDioramaShadows, int64_t{2});
    store.Set(Keys::kAutoDepth, int64_t{1});
    store.Set(Keys::kInvertDepth, true);
    c = Diorama::ReadConfig(store, "");
    CHECK(c.depth_level == 3u);
    CHECK(c.style == StereoStyle::Diorama3D);
    CHECK(c.volume == VolumeMode::Slices);
    CHECK(c.shadow_mode == 2u);
    CHECK(c.auto_depth == AutoDepthMode::Dynamic);
    CHECK(c.invert_depth);
    CHECK(Diorama::LayersShown(c));

    // A game's own value wins.
    store.Set(UI::PerGameKey(Keys::kLayerSeparation, "SLPS-01234"), int64_t{0});
    store.Set(UI::PerGameKey(Keys::kInvertDepth, "SLPS-01234"), false);
    c = Diorama::ReadConfig(store, "SLPS-01234");
    CHECK(c.depth_level == 0u);
    CHECK_FALSE(c.invert_depth);
    CHECK_FALSE(Diorama::LayersShown(c));
    // Stereo Screen's rows: Azahar's defaults (Both Eyes, Black); a stored Overscan reads as Black.
    CHECK(Diorama::ReadStereoScreen(store, "").dominant_eye == 0u);
    CHECK(Diorama::ReadStereoScreen(store, "").edge_fill == 3u);
    store.Set(Keys::kEdgeFill, int64_t{2});
    CHECK(Diorama::ReadStereoScreen(store, "").edge_fill == 3u);
    store.Set(Keys::kEdgeFill, int64_t{1});
    store.Set(Keys::kDominantEye, int64_t{2});
    CHECK(Diorama::ReadStereoScreen(store, "").edge_fill == 1u);
    CHECK(Diorama::ReadStereoScreen(store, "").dominant_eye == 2u);
    // Shader in Diorama: on by default, the Shader's id and Shader Strength / 100 for the layers.
    CHECK(Diorama::ReadConfig(store, "").shader_id == 0u); // Shader Off
    store.Set(Keys::kShader, int64_t{8});
    store.Set(Keys::kShaderStrength, 40.0);
    CHECK(Diorama::ReadConfig(store, "").shader_id == 8u);
    CHECK(std::abs(Diorama::ReadConfig(store, "").shader_strength - 0.4f) < 1e-6f);
    store.Set(Keys::kShader, int64_t{7}); // Custom, which Azahar leaves out
    CHECK(Diorama::ReadConfig(store, "").shader_id == 7u);
    CHECK(Diorama::ReadConfig(store, "").shader_strength == 1.0f); // a file has no Shader Strength
    store.Set(Keys::kDioramaShader, false);
    CHECK(Diorama::ReadConfig(store, "").shader_id == 0u);
    store.Set(UI::PerGameKey(Keys::kDioramaShader, "SLPS-01234"), true); // the game's own
    CHECK(Diorama::ReadConfig(store, "SLPS-01234").shader_id == 7u);
    store.Set(Keys::kStereoStyle, int64_t{0}); // Stereo Screen is the screen: always
    CHECK(Diorama::ReadConfig(store, "").shader_id == 7u);
    // Out of range: clamped to Azahar's 6.
    store.Set(Keys::kLayerSeparation, int64_t{9});
    CHECK(Diorama::ReadConfig(store, "").depth_level == 6u);
}

TEST_CASE(ShaderGains, "[psxr][diorama]") {
    using namespace PSXR::VR;
    g_case = "PSXR: the Shader's gains over a console pixel's 3x3 texels";
    const auto at = [](const Diorama::LayerGain& g, int x, int y, int ch, float lum) {
        const auto i = static_cast<std::size_t>(x), j = static_cast<std::size_t>(y),
                   c = static_cast<std::size_t>(ch);
        return g.base[i][c] + g.amp[i][c] * (g.row_dark[j] + (g.row_bright[j] - g.row_dark[j]) * lum);
    };
    const Diorama::LayerGain crt = Diorama::GainOf(8);
    CHECK(at(crt, 0, 1, 0, 0.5f) > 1.1f);                        // a scanline's middle, its red stripe
    CHECK(at(crt, 0, 0, 0, 0.5f) < at(crt, 0, 1, 0, 0.5f) - 0.2f); // between two lines
    CHECK(at(crt, 0, 0, 0, 1.0f) > at(crt, 0, 0, 0, 0.0f));      // a bright line is wider
    CHECK(at(crt, 0, 1, 0, 0.5f) > at(crt, 1, 1, 0, 0.5f));      // red is brightest in the red stripe
    const Diorama::LayerGain dots = Diorama::GainOf(1);
    CHECK(at(dots, 1, 1, 1, 0.5f) > at(dots, 0, 0, 1, 0.5f) + 0.1f);
    CHECK(std::abs(at(Diorama::GainOf(0), 2, 0, 1, 0.3f) - 1.0f) < 1e-5f);
}

TEST_CASE(CoreSays2D, "[psxr][diorama]") {
    g_case = "PSXR: the core's <prefix>_has_3d and psxr_layers";
    using PSXR::VR::Diorama::CoreLayersState;
    using PSXR::VR::Diorama::StateFromOptions;
    CHECK(StateFromOptions({}) == CoreLayersState::None);
    CHECK(StateFromOptions({{"psxr_layers", "disabled"}}) == CoreLayersState::None);
    CHECK(StateFromOptions({{"psxr_layers", "disabled"}, {"psxr_ps1_has_3d", "false"}}) ==
          CoreLayersState::Is2D);
    CHECK(StateFromOptions({{"psxr_layers", "disabled"}, {"psxr_ps1_has_3d", "true"}}) ==
          CoreLayersState::Has3D);
    // 2D but no layers option: nothing to turn on.
    CHECK(StateFromOptions({{"armsx2_has_3d", "false"}}) == CoreLayersState::None);
    CHECK(StateFromOptions({{"armsx2_has_3d", "true"}}) == CoreLayersState::Has3D);
}

TEST_CASE(DioramaOptionsSetsCore, "[psxr][diorama]") {
    g_case = "PSXR: psxr_layers on only for a 2D game with Layer Separation above 0";
    using namespace PSXR::VR;
    MemorySettingsStore store;
    std::vector<std::pair<std::string, std::string>> sets;
    std::vector<Diorama::CoreOptionInfo> declared = {{"psxr_layers", "disabled"},
                                                     {"psxrtest_has_3d", "false"}};
    {
        Diorama::DioramaOptions options(store, "GAME");
        options.Attach(
            [&](const std::string& k, const std::string& v) {
                sets.emplace_back(k, v);
                return true;
            },
            [&] { return declared; });
        CHECK(Diorama::CurrentCoreState() == Diorama::CoreLayersState::Is2D);
        CHECK_FALSE(options.LayersOn());
        REQUIRE(sets.size() == 1u);
        CHECK(sets.back().second == "disabled");
        store.Set(Keys::kThreeDDepth, int64_t{0});
        store.Set(Keys::kLayerSeparation, int64_t{2});
        CHECK(options.LayersOn()); // Stereo Screen moves the layers too
        CHECK(sets.back() == std::make_pair(std::string("psxr_layers"), std::string("enabled")));
        store.Set(UI::PerGameKey(Keys::kStereoStyle, "GAME"), int64_t{Keys::kStereoStyleDiorama});
        CHECK(options.LayersOn());
        store.Set(UI::PerGameKey(Keys::kLayerSeparation, "GAME"), int64_t{0});
        CHECK_FALSE(options.LayersOn()); // the game's own Off
        CHECK(sets.back().second == "disabled");
        store.Erase(UI::PerGameKey(Keys::kLayerSeparation, "GAME"));
        CHECK(options.LayersOn());
        // The core finds the game is 3D after all.
        declared[1].value = "true";
        options.Poll();
        CHECK(Diorama::CurrentCoreState() == Diorama::CoreLayersState::Has3D);
        CHECK_FALSE(options.LayersOn());
        // Game Type 2D: the layers, whatever the core says; 3D: never.
        const std::string type = UI::PerGameKey(Keys::kGameType, "GAME");
        store.Set(type, int64_t{Keys::kGameType2D});
        CHECK(Diorama::CurrentCoreState() == Diorama::CoreLayersState::Is2D && options.LayersOn());
        declared[1].value = "false";
        store.Set(type, int64_t{Keys::kGameType3D});
        options.Poll();
        CHECK(Diorama::CurrentCoreState() == Diorama::CoreLayersState::Has3D);
        CHECK_FALSE(options.LayersOn());
        store.Set(UI::PerGameKey(Keys::kSeen3D, "GAME"), true); // known as 3D from an earlier time
        store.Set(type, int64_t{Keys::kGameTypeAuto});
        CHECK_FALSE(options.LayersOn());
        store.Set(type, int64_t{Keys::kGameType2D});
        CHECK(options.LayersOn());
        options.Attach({}, {});
        CHECK(Diorama::CurrentCoreState() == Diorama::CoreLayersState::None);
    }
}

TEST_CASE(MenuRows, "[psxr][diorama]") {
    g_case = "PSXR: the menu's Diorama rows: Azahar's names and choices, shown under Layer "
             "Separation, locked without layers";
    using namespace PSXR::VR::UI;
    const SettingRow& sep = GetSettingRow(SettingId::LayerSeparation);
    CHECK(sep.label == "Layer Separation");
    CHECK(sep.tooltip == "How far apart the layers are. 0 turns it off.");
    CHECK(FormatValue(sep, 0) == "Off");
    CHECK(FormatValue(sep, 6) == "6");
    CHECK(sep.scope == Scope::PerGame);
    const SettingRow& style = GetSettingRow(SettingId::StereoStyle);
    CHECK(style.label == "3D Style");
    REQUIRE(style.options.size() == 2u);
    CHECK(style.options[0].label == "Stereo Screen");
    CHECK(style.options[1].label == "Diorama");
    const SettingRow& thick = GetSettingRow(SettingId::LayerThickness);
    CHECK(thick.label == "Layer Thickness");
    REQUIRE(thick.options.size() == 4u);
    CHECK(thick.options[2].label == "Bas-Relief");
    CHECK(GetSettingRow(SettingId::DioramaShadows).label == "Shadows");
    CHECK(GetSettingRow(SettingId::AutoDepth).options[1].label == "By Role");
    CHECK(GetSettingRow(SettingId::InvertDepth).label == "Invert Depth");
    const SettingRow& dominant = GetSettingRow(SettingId::LayerDominantEye);
    CHECK(dominant.label == "Dominant Eye");
    CHECK(dominant.key == GetSettingRow(SettingId::DominantEye).key); // host3d's, one setting
    CHECK(dominant.tooltip == "Which eye sees the picture unshifted.");
    REQUIRE(dominant.options.size() == 3u);
    CHECK(dominant.options[0].label == "Both Eyes");
    const SettingRow& edges = GetSettingRow(SettingId::EdgeFill);
    CHECK(edges.label == "Edge Fill");
    CHECK(edges.tooltip == "What fills the gap at the screen's sides.");
    REQUIRE(edges.options.size() == 3u); // Azahar's Overscan left out
    CHECK(edges.options[0].label == "Stretch");
    CHECK(edges.options[1].label == "Crop");
    CHECK(edges.options[2].label == "Black");
    CHECK(edges.options[2].value == 3.0); // Azahar's stored values
    CHECK(edges.default_value == 3.0);

    SettingState st;
    st.layers_ok = true;
    const auto shown = [&](SettingId id) { return IsShown(GetSettingRow(id), st); };
    CHECK(shown(SettingId::LayerSeparation));
    CHECK_FALSE(shown(SettingId::StereoStyle)); // Layer Separation Off
    CHECK_FALSE(shown(SettingId::InvertDepth));
    st.Set(SettingId::LayerSeparation, 3);
    CHECK(shown(SettingId::StereoStyle));
    CHECK(shown(SettingId::InvertDepth));
    CHECK_FALSE(shown(SettingId::LayerThickness)); // Stereo Screen
    CHECK(shown(SettingId::LayerDominantEye));
    CHECK_FALSE(shown(SettingId::DominantEye)); // host3d's row: one Dominant Eye at a time
    CHECK(shown(SettingId::EdgeFill));
    st.Set(SettingId::StereoStyle, PSXR::VR::Keys::kStereoStyleDiorama);
    CHECK_FALSE(shown(SettingId::LayerDominantEye));
    CHECK(shown(SettingId::DominantEye));
    CHECK_FALSE(shown(SettingId::EdgeFill));
    CHECK(shown(SettingId::LayerThickness));
    CHECK(shown(SettingId::DioramaShadows));
    CHECK(shown(SettingId::AutoDepth));
    // Shader in Diorama: only while there is a Shader and the layers are a Diorama.
    CHECK_FALSE(shown(SettingId::DioramaShader)); // Shader Off
    const SettingRow& in_layers = GetSettingRow(SettingId::DioramaShader);
    CHECK(in_layers.label == "Shader in Diorama");
    CHECK(in_layers.default_value == 1.0);
    for (const double shader : {1.0, 7.0, 8.0}) {
        st.Set(SettingId::Shader, shader);
        CHECK(shown(SettingId::DioramaShader));
    }
    CHECK(GetLock(in_layers, st) == Lock::None);
    st.Set(SettingId::StereoStyle, PSXR::VR::Keys::kStereoStyleScreen);
    CHECK_FALSE(shown(SettingId::DioramaShader));
    st.Set(SettingId::StereoStyle, PSXR::VR::Keys::kStereoStyleDiorama);
    st.Set(SettingId::LayerSeparation, 0);
    CHECK_FALSE(shown(SettingId::DioramaShader));
    st.Set(SettingId::LayerSeparation, 3);
    const auto was = st.three_d; // a 3D game: with the other layer rows
    st.three_d.known = st.three_d.has_3d = true;
    CHECK_FALSE(shown(SettingId::DioramaShader));
    st.three_d = was;
    st.Set(SettingId::Shader, 0);
    // Key Colour still shows only under Chroma Key (shown_with without shown_unless).
    CHECK_FALSE(shown(SettingId::KeyColor));

    st.Set(SettingId::ThreeDDepth, 0); // the 3D games' (menu_settings_3d.cpp)
    CHECK(GetLock(GetSettingRow(SettingId::LayerSeparation), st) == Lock::None);
    CHECK(GetLock(GetSettingRow(SettingId::LayerDominantEye), st) == Lock::None);
    st.layers_ok = false;
    CHECK(GetLock(GetSettingRow(SettingId::LayerSeparation), st) == Lock::NoLayers);
    st.game_3d = true;
    CHECK(GetLock(GetSettingRow(SettingId::LayerThickness), st) == Lock::Game3D);
    CHECK(GetLock(GetSettingRow(SettingId::Distance), st) == Lock::None);
    CHECK_FALSE(ExplainLock(Lock::NoLayers).empty());
}

} // namespace

int main() {
    CurvedPointConcentric();
    SpanAndOffsets();
    MailboxPublish();
    SkipAndSlices();
    ExtrudedWalls();
    RouterRoles();
    SceneIsNoHud();
    WindowBox();
    ShadowCasters();
    FillHiddenReference();
    SettingsAsConfig();
    ShaderGains();
    CoreSays2D();
    DioramaOptionsSetsCore();
    MenuRows();
    std::printf("diorama_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
