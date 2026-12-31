// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Boto VR's one settings table (MenuSettings.*, 51cf92b46c) over PSXR's settings store;
// wording from Azahar VR's tab_menu.cpp (sr-fix 4d7449145) where the feature is the same.

#include "vr/menu/menu_settings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "frame_xr/immersive_layout.h" // Horizontal and Vertical Scale: the range
#include "frame_xr/immersive_names.h" // PSXR next-scale: World Scale's label, tooltip and stops
#include "vr/foveation/foveation_rows.h" // PSXR foveation
#include "vr/menu/menu_settings_3d.h"
#include "vr/post/post_shaders.h"
#include "vr/post/shader_files.h"
#include "vr/framegen/dll_files.h"
#include "vr/post/super_res.h"
#include "vr/settings_keys.h"
#include "video_core/vr_hud_spacing.h" // PSXR n-immersive: HUD Spacing's range

namespace PSXR::VR::UI {
namespace {

std::size_t Index(SettingId id) {
    return static_cast<std::size_t>(id);
}

// PSXR shaders: whether the game is shown Immersive (no screen, so no shader).
bool ImmersiveOn(const SettingState& state) {
    return state.Get(SettingId::ImmersiveMode) != 0.0; // host3d's Immersive Mode
}

SettingRow Row(SettingId id, const char* key, MenuSection section, RowKind kind, const char* label,
               const char* tooltip, Stored stored, double default_value, Scope scope) {
    SettingRow row;
    row.id = id;
    row.key = key;
    row.section = section;
    row.kind = kind;
    row.label = label;
    row.tooltip = tooltip;
    row.stored = stored;
    row.default_value = default_value;
    row.scope = scope;
    return row;
}

SettingRow Slider(SettingId id, const char* key, MenuSection section, const char* label,
                  const char* tooltip, double default_value, Scope scope, double minimum,
                  double maximum, double step, const char* unit, int decimals) {
    SettingRow row = Row(id, key, section, RowKind::Slider, label, tooltip, Stored::Double,
                         default_value, scope);
    row.minimum = minimum;
    row.maximum = maximum;
    row.step = step;
    row.unit = unit;
    row.decimals = decimals;
    return row;
}

SettingRow Choice(SettingId id, const char* key, MenuSection section, RowKind kind,
                  const char* label, const char* tooltip, double default_value, Scope scope,
                  std::vector<SettingOption> options) {
    SettingRow row = Row(id, key, section, kind, label, tooltip, Stored::Int, default_value, scope);
    row.options = std::move(options);
    return row;
}

std::vector<SettingRow> MakeRows() {
    using enum SettingId;
    std::vector<SettingRow> rows;

    // ---- Position (Boto VR's Screen rows; Azahar's Screen Curve and Aspect Ratio) ----
    rows.push_back(Slider(Distance, Keys::kScreenDistance, MenuSection::Screen, "Distance",
                          "How far away the screen is.", Keys::kScreenDistanceDefault,
                          Scope::PerGame, 0.5, 6.0, 0.1, " m", 1));
    rows.push_back(Slider(Size, Keys::kScreenHeight, MenuSection::Screen, "Size",
                          "How tall the screen is.", Keys::kScreenHeightDefault, Scope::PerGame,
                          0.3, 4.0, 0.1, " m", 1));
    {
        // Azahar's steps (input/screen_rig.h kCurveStepsDeg), stored in degrees.
        SettingRow curve =
            Slider(ScreenCurve, Keys::kScreenCurve, MenuSection::Screen, "Screen Curve",
                   "Bends the screen so its sides come toward you.", Keys::kScreenCurveDefault,
                   Scope::PerGame, 0, 90, 15, "°", 0);
        curve.stored = Stored::Int;
        for (int degrees : {0, 15, 30, 45, 60, 75, 90}) {
            curve.options.push_back({degrees == 0 ? "Off" : std::to_string(degrees) + "°",
                                     static_cast<double>(degrees), {}});
        }
        rows.push_back(std::move(curve));
    }
    rows.push_back(Choice(AspectRatio, Keys::kAspectRatio, MenuSection::Screen, RowKind::Segmented,
                          "Aspect Ratio",
                          "The screen's aspect ratio, for games or mods that change it.",
                          Keys::kAspectRatioDefault, Scope::PerGame,
                          {{"Automatic", Keys::kAspectAutomatic, {}},
                           {"Standard (4:3)", Keys::kAspectStandard, {}},
                           {"Widescreen (16:9)", Keys::kAspectWide, {}}}));

    // ---- Controls, Buttons (CONTROLS.md; Face Buttons is Azahar's row) ----
    {
        SettingRow face = Choice(
            FaceButtons, Keys::kFaceButtons, MenuSection::Buttons, RowKind::Segmented,
            "Face Buttons",
            "How A, B, X and Y map to the game's buttons. Alternate puts Triangle on the right "
            "controller and Circle on the left.",
            Keys::kFaceByPosition, Scope::PerGame,
            {{"By Position", Keys::kFaceByPosition, {}}, {"Alternate", Keys::kFaceAlternate, {}}});
        face.profiles = Profiles::Quest; // the Frame's four are in one diamond
        rows.push_back(std::move(face));
    }
    {
        SettingRow shoulders =
            Choice(Shoulders, Keys::kShoulders, MenuSection::Buttons, RowKind::Segmented,
                   "Shoulders", "Which buttons the triggers are. The grips are the other two.",
                   Keys::kShouldersL1R1, Scope::PerGame,
                   {{"L1 and R1", Keys::kShouldersL1R1, {}}, {"L2 and R2", Keys::kShouldersL2R2, {}}});
        shoulders.profiles = Profiles::Quest; // the Frame has bumpers and triggers
        shoulders.consoles = Consoles::PS1 | Consoles::PS2;
        rows.push_back(std::move(shoulders));
    }
    rows.push_back(Choice(LeftStick, Keys::kLeftStick, MenuSection::Buttons, RowKind::Segmented,
                          "Left Stick",
                          "Auto makes it the D-Pad while the game's controller is digital.",
                          Keys::kLeftStickAuto, Scope::PerGame,
                          {{"Auto", Keys::kLeftStickAuto, {}},
                           {"Stick", Keys::kLeftStickStick, {}},
                           {"D-Pad", Keys::kLeftStickDPad, {}}}));

    // ---- Settings, General ----
    rows.push_back(Row(MenuPausesGame, Keys::kMenuPausesGame, MenuSection::General,
                       RowKind::Switch, "Menu Pauses Game",
                       "Pauses the game while this menu is open.", Stored::Bool,
                       Keys::kMenuPausesGameDefault ? 1.0 : 0.0, Scope::Global));
    // Azahar VR's Window Scale (vr_window_scale, global): PSXR's Window in VR (frame_mirror.cpp).
    rows.push_back(Choice(WindowScale, Keys::kWindowScale, MenuSection::General, RowKind::Segmented,
                          "Window Scale", "The size of text and buttons in PSXR's window.",
                          Keys::kWindowScaleDefault, Scope::Global,
                          {{"100%", 100, {}}, {"150%", 150, {}}, {"200%", 200, {}}}));
    // PSXR next-rows: Azahar VR's Fast Forward rows (tab_menu.cpp: names, choices, tooltips; Fast
    // Forward Audio is per game there, Fast Forward Speed global).
    rows.push_back(Choice(FastForwardSpeed, Keys::kFastForwardSpeed, MenuSection::General,
                          RowKind::Segmented, "Fast Forward Speed",
                          "How fast View + Right Trigger runs the game.",
                          Keys::kFastForwardSpeedDefault, Scope::Global,
                          {{"150%", 150, {}}, {"200%", 200, {}}, {"300%", 300, {}},
                           {"400%", 400, {}}}));
    {
        SettingRow audio = Choice(
            FastForwardAudio, Keys::kFastForwardAudio, MenuSection::General, RowKind::Dropdown,
            "Fast Forward Audio", "How the sound plays while fast forwarding.", 1,
            Scope::PerGame,
            {{"Sped Up", 0, "The sound plays faster and higher."},
             {"Normal Pitch", 1, "The sound plays faster at its own pitch."},
             {"Normal Speed (Experimental)", 2, "The sound plays at normal speed."},
             {"Muted", 3, "No sound while fast forwarding."}});
        audio.stored = Stored::Name; // vr/audio's words
        audio.names = {"sped_up", "normal_pitch", "normal_speed", "muted"};
        rows.push_back(std::move(audio));
    }
    // PSXR next-picture: Azahar VR's Use All CPU Cores (tab_menu.cpp: after Menu Sounds, only
    // where the session narrowed the CPUs; label and tooltip as patch 0004 gives them).
    {
        SettingRow cpu = Row(UseAllCpuCores, Keys::kUseAllCpuCores, MenuSection::General,
                             RowKind::Switch, "Use All CPU Cores",
                             "Lets PSXR use all 8 of the Frame's CPU cores, the fastest one too.",
                             Stored::Bool, Keys::kUseAllCpuCoresDefault ? 1.0 : 0.0,
                             Scope::Global);
        cpu.shown_if = [](const SettingState& state) { return state.cpu_narrowed; };
        rows.push_back(std::move(cpu));
    }
    // PSXR next-controls: Azahar VR's Saves rows (tab_menu.cpp: labels, tooltips, Every's stops)
    rows.push_back(Row(Autosave, Keys::kAutosave, MenuSection::General, RowKind::Switch,
                       "Autosave",
                       "Saves on its own as you play, when this menu opens and when the game "
                       "closes.",
                       Stored::Bool, Keys::kAutosaveDefault ? 1.0 : 0.0, Scope::PerGame));
    rows.push_back(Choice(AutosaveEvery, Keys::kAutosaveEvery, MenuSection::General,
                          RowKind::Segmented, "Every", "Minutes of play between autosaves.",
                          Keys::kAutosaveEveryDefault, Scope::PerGame,
                          {{"1 Min", 1, {}}, {"2 Min", 2, {}}, {"5 Min", 5, {}}, {"10 Min", 10, {}},
                           {"15 Min", 15, {}}}));
    rows.push_back(Slider(AutosaveKeep, Keys::kAutosaveKeep, MenuSection::General, "Keep",
                          "How many autosaves the game keeps. The oldest go.",
                          Keys::kAutosaveKeepDefault, Scope::PerGame, 1, 10, 1, "", 0));
    // PSXR covers: Azahar's row and words (common/cover_strings.h)
    rows.push_back(Row(DownloadGameCovers, Keys::kDownloadGameCovers, MenuSection::General,
                       RowKind::Switch, "Download Game Covers",
                       "Covers of the games in your list for the VR menu's Games tab, downloaded "
                       "from libretro-thumbnails on GitHub.",
                       Stored::Bool, Keys::kDownloadGameCoversDefault ? 1.0 : 0.0, Scope::Global));

    // ---- Settings, Graphics ----
    AddThreeDHeader(rows); // PSXR host3d: Stereoscopic 3D first (menu_settings_3d.cpp)
    // PSXR diorama: 2D games' layers (Azahar VR's order in tab_menu.cpp: Layer Separation, 3D Style,
    // then Stereo Screen's Dominant Eye or the Diorama's rows, Invert Depth, Edge Fill). Azahar's
    // names, choices and tooltips. The first rows of a 2D game (the core says <prefix>_has_3d false and
    // hands over its layers); a 3D game has the 3D rows instead (DioramaShown, ThreeDShown). The rest
    // drop down under Layer Separation while it is above 0, the Diorama's under 3D Style: Diorama.
    {
        SettingRow separation =
            Slider(LayerSeparation, Keys::kLayerSeparation, MenuSection::Display,
                   "Layer Separation", "How far apart the layers are. 0 turns it off.",
                   Keys::kLayerSeparationDefault, Scope::PerGame, 0, 6, 1, "", 0);
        separation.stored = Stored::Int;
        for (int level = 0; level <= 6; level++) {
            separation.options.push_back(
                {level == 0 ? "Off" : std::to_string(level), static_cast<double>(level), {}});
        }
        rows.push_back(std::move(separation));
        const auto under_separation = [](SettingRow row) {
            row.shown_with = LayerSeparation;
            row.shown_value = 0;
            row.shown_unless = true;
            return row;
        };
        const auto under_diorama = [&](SettingRow row) {
            row = under_separation(std::move(row));
            row.also_shown_with = StereoStyle;
            row.also_shown_value = Keys::kStereoStyleDiorama;
            return row;
        };
        const auto under_screen = [&](SettingRow row) {
            row = under_separation(std::move(row));
            row.also_shown_with = StereoStyle;
            row.also_shown_value = Keys::kStereoStyleScreen;
            return row;
        };
        rows.push_back(under_separation(Choice(
            StereoStyle, Keys::kStereoStyle, MenuSection::Display, RowKind::Segmented, "3D Style",
            "How the layers are shown in 3D.", Keys::kStereoStyleDefault, Scope::PerGame,
            {{"Stereo Screen", Keys::kStereoStyleScreen, "3D on a flat screen, like a 3D TV."},
             {"Diorama", Keys::kStereoStyleDiorama, "Each layer floats at its own distance."}})));
        // host3d's Dominant Eye (one key); in its place here while the layers use it.
        rows.push_back(under_screen(Choice(
            LayerDominantEye, Keys::kDominantEye, MenuSection::Display, RowKind::Segmented,
            "Dominant Eye", "Which eye sees the picture unshifted.", Keys::kDominantEyeDefault,
            Scope::PerGame,
            {{"Both Eyes", 0, "Both eyes shift a little."}, {"Left", 1, {}}, {"Right", 2, {}}})));
        rows.push_back(under_diorama(Choice(
            LayerThickness, Keys::kLayerThickness, MenuSection::Display, RowKind::Segmented,
            "Layer Thickness", "Makes the layers thick instead of flat.",
            Keys::kLayerThicknessDefault, Scope::PerGame,
            {{"Flat", 0, {}},
             {"Slices", 1, "Stacks copies."},
             {"Bas-Relief", 2, "Brighter parts stick out."},
             {"Extruded", 3, "Adds sides."}})));
        rows.push_back(under_diorama(Choice(
            DioramaShadows, Keys::kDioramaShadows, MenuSection::Display, RowKind::Segmented,
            "Shadows", "Front layers cast shadows on the ones behind.",
            Keys::kDioramaShadowsDefault, Scope::PerGame,
            {{"Off", 0, {}}, {"Soft", 1, {}}, {"Strong", 2, {}}})));
        rows.push_back(under_diorama(Choice(
            AutoDepth, Keys::kAutoDepth, MenuSection::Display, RowKind::Segmented, "Auto Depth",
            "Sets each layer's depth from what it shows.", Keys::kAutoDepthDefault,
            Scope::PerGame,
            {{"Off", 0, {}}, {"By Role", 1, "Moves layers forward or back by what's on them."}})));
        rows.push_back(under_separation(
            Row(InvertDepth, Keys::kInvertDepth, MenuSection::Display, RowKind::Switch,
                "Invert Depth", "Puts the background in front.", Stored::Bool,
                Keys::kInvertDepthDefault ? 1.0 : 0.0, Scope::PerGame)));
        // Azahar's Overscan ("Shows the game's hidden edge.") is left out: the host has only the
        // game's picture, nothing beyond it.
        rows.push_back(under_screen(Choice(
            EdgeFill, Keys::kEdgeFill, MenuSection::Display, RowKind::Segmented, "Edge Fill",
            "What fills the gap at the screen's sides.", Keys::kEdgeFillDefault, Scope::PerGame,
            {{"Stretch", Keys::kEdgeFillStretch, "Repeats the edge."},
             {"Crop", Keys::kEdgeFillCrop, "Trims both sides."},
             {"Black", Keys::kEdgeFillBlack, "Leaves it black."}})));
    }
    AddThreeDRows(rows); // 3D Conversion, 3D Depth and theirs; Immersive Mode
    // PSXR next-rows: Azahar VR's Internal Resolution (one row per console: its own key and
    // steps, "Nx (W x H)" from the console's own pixels), Dynamic Resolution and Refresh Rate,
    // right under the 3D block as under Azahar's 3D Depth.
    {
        struct Res {
            SettingId id;
            const char* key;
            int fallback, max, w, h;
            uint8_t console;
        };
        for (const Res& r : {Res{InternalResolutionPs1, Keys::kInternalResolutionPs1,
                                 Keys::kInternalResolutionPs1Default,
                                 Keys::kInternalResolutionPs1Max, 320, 240, Consoles::PS1},
                             Res{InternalResolutionPs2, Keys::kInternalResolutionPs2,
                                 Keys::kInternalResolutionPs2Default,
                                 Keys::kInternalResolutionPs2Max, 640, 448, Consoles::PS2},
                             Res{InternalResolutionPsp, Keys::kInternalResolutionPsp,
                                 Keys::kInternalResolutionPspDefault,
                                 Keys::kInternalResolutionPspMax, 480, 272, Consoles::PSP}}) {
            std::vector<SettingOption> steps;
            for (int n = 1; n <= r.max; n++) {
                steps.push_back({std::to_string(n) + "x (" + std::to_string(r.w * n) + " x " +
                                     std::to_string(r.h * n) + ")",
                                 static_cast<double>(n), {}});
            }
            SettingRow row = Choice(r.id, r.key, MenuSection::Display, RowKind::Dropdown,
                                    "Internal Resolution",
                                    "How sharp the game is drawn. Higher needs more of the GPU.",
                                    r.fallback, Scope::PerGame, std::move(steps));
            row.consoles = r.console;
            rows.push_back(std::move(row));
        }
    }
    // Texture Filter (Azahar's row; drafts: the choices and tooltips). vr/stereo/texture_filter.h
    // has what each choice sets in the core, in this order.
    {
        struct Filters {
            SettingId id;
            const char* key;
            uint8_t console;
            std::vector<SettingOption> options;
        };
        for (Filters& f : std::vector<Filters>{
                 {TextureFilterPs1, Keys::kTextureFilterPs1, Consoles::PS1,
                  {{"Nearest", 0, "Sharp pixels, the same as on a PlayStation."},
                   {"Bilinear", 1, "Smooth textures."},
                   {"JINC2", 2, "Smooth, with sharper edges than Bilinear. Needs more of the GPU."},
                   {"xBR", 3, "Redraws pixel edges as clean lines. Needs the most of the GPU."}}},
                 {TextureFilterPs2, Keys::kTextureFilterPs2, Consoles::PS2,
                  {{"Game", 0, "The filter the game picks."},
                   {"Nearest", 1, "Sharp pixels. Some games may look wrong."},
                   {"Bilinear", 2, "Smooth textures in 3D, with 2D left alone. Some games may look wrong."},
                   {"Anisotropic", 3,
                    "The game's filter, with less shimmer on floors and walls seen from the side. "
                    "Needs more of the GPU."}}},
                 {TextureFilterPsp, Keys::kTextureFilterPsp, Consoles::PSP,
                  {{"Game", 0, "The filter the game picks."},
                   {"Nearest", 1, "Sharp pixels."},
                   {"Bilinear", 2, "Smooth textures."},
                   {"Max Quality", 3, "The game's filter, with less shimmer in the distance."}}}}) {
            SettingRow row = Choice(f.id, f.key, MenuSection::Display, RowKind::Segmented,
                                    "Texture Filter", "How the game's textures are smoothed.",
                                    Keys::kTextureFilterDefault, Scope::PerGame, std::move(f.options));
            row.consoles = f.console;
            rows.push_back(std::move(row));
        }
    }
    // Dynamic Resolution (Azahar's vr_dynamic_resolution, global): its controller is Azahar's
    // (vr/dynamic_res.h); it only takes Immersive's steps off, so it is locked for a game without
    // Immersive (GetLock).
    rows.push_back(Row(DynamicResolution, Keys::kDynamicResolution, MenuSection::Display, RowKind::Switch,
                       "Dynamic Resolution", "Lowers the resolution a step while the GPU cannot keep up.",
                       Stored::Bool, Keys::DynamicResolutionDefault() ? 1.0 : 0.0, Scope::Global));
    {
        std::vector<SettingOption> rates{{"Off", 0, {}}, {"Auto", 1, {}}};
        for (const int hz : kRefreshRates) {
            rates.push_back({std::to_string(hz) + " Hz", static_cast<double>(hz), {}});
        }
        rows.push_back(Choice(RefreshRate, Keys::kRefreshRate, MenuSection::Display,
                              RowKind::Dropdown, "Refresh Rate",
                              "Off keeps the headset rate. Auto picks 120 Hz for 60 FPS and 90 or "
                              "120 Hz for 30 FPS.",
                              Keys::kRefreshRateDefault, Scope::PerGame, std::move(rates)));
    }
    // ---- Settings, Graphics: PSXR shaders, the Picture block (Azahar VR's rows, names, choices,
    // tooltips and order: Shader, then Custom Shader or Shader Strength and CRT Curvature). It goes
    // right below the 3D block. ----
    {
        // PSXR super resolution: Azahar's Super Resolution and Sharpness, first in the Picture
        // block (Azahar's Graphics order: before Frame Generation and Shader). Drafts as Azahar's;
        // SGSR 2's tooltip says PlayStation cores where Azahar's says 3DS games.
        using Post::SuperResMode;
        rows.push_back(Choice(
            SuperResolution, Keys::kSuperResolution, MenuSection::Display, RowKind::Segmented,
            "Super Resolution", "Sharpens or upscales the game's picture.",
            Keys::kSuperResolutionDefault, Scope::PerGame,
            {{Post::SuperResLabel(SuperResMode::Off), 0, {}},
             {Post::SuperResLabel(SuperResMode::AmdCas), 1, "Sharpens the picture."},
             {Post::SuperResLabel(SuperResMode::Sgsr1), 2, "Upscales from the current frame."},
             {Post::SuperResLabel(SuperResMode::Sgsr2), 3,
              "Blends earlier frames to upscale, like SGSR 2, but guesses motion from the picture "
              "since PlayStation games give no motion data."}}));
        SettingRow sharpness = Slider(SuperResolutionSharpness, Keys::kSuperResolutionSharpness,
                                      MenuSection::Display, "Sharpness",
                                      "How strongly edges are sharpened.",
                                      Keys::kSuperResolutionSharpnessDefault, Scope::PerGame, 0,
                                      100, 5, "%", 0);
        sharpness.shown_if = [](const SettingState& state) {
            return state.Get(SuperResolution) > 0.0;
        };
        rows.push_back(std::move(sharpness));

        // PSXR frame gen: Azahar's Frame Generation, Import Lossless.dll and Flow Scale (drafts as
        // Azahar's). Azahar shows Import and Flow Scale only while Frame Generation is on; here
        // Import shows too while no Lossless.dll is found, as Frame Generation is locked until then.
        rows.push_back(Choice(
            FrameGen, Keys::kFrameGen, MenuSection::Display, RowKind::Segmented,
            "Frame Generation",
            "Adds frames with Lossless Scaling Frame Generation (LSFG, Performance mode), from your "
            "own Lossless.dll.",
            Keys::kFrameGenDefault, Scope::PerGame,
            {{"Off", 0, {}},
             {"2x", 1, "Doubles the frame rate."},
             {"3x", 2, "Triples the frame rate."},
             {"60", 3, "Adds frames up to 60 FPS."},
             {"90", 4, "Adds frames up to 90 FPS."},
             {"120", 5, "Adds frames up to 120 FPS."}}));
        SettingRow import = Choice(
            ImportLosslessDll, "", MenuSection::Display, RowKind::Dropdown, "Import Lossless.dll",
            "Copies Lossless.dll from your Lossless Scaling install so Frame Generation can use it.",
            0, Scope::Global, {});
        import.shown_if = [](const SettingState& state) {
            return state.Get(FrameGen) > 0.0 || !state.lossless_dll;
        };
        rows.push_back(std::move(import));
        SettingRow flow = Slider(FrameGenFlow, Keys::kFrameGenFlow, MenuSection::Display,
                                 "Flow Scale", "How finely LSFG tracks motion; lower uses less GPU.",
                                 Keys::kFrameGenFlowDefault, Scope::PerGame, 25, 100, 5, "%", 0);
        flow.shown_if = [](const SettingState& state) { return state.Get(FrameGen) > 0.0; };
        rows.push_back(std::move(flow));
        // PSXR foveation: Azahar's place, after Frame Generation's rows, right before Shader.
        Foveation::AddRows(rows);
        std::vector<SettingOption> choices;
        for (const Post::PostShaderId id : Post::ShadersFor("")) {
            choices.push_back({Post::ShaderLabel(id), static_cast<double>(id), {}});
        }
        rows.push_back(Choice(Shader, Keys::kShader, MenuSection::Display, RowKind::Dropdown,
                              "Shader", "A filter over the screen, like an LCD grid or a CRT.",
                              Keys::kShaderDefault, Scope::PerGame, std::move(choices)));
        // Options are the shader folders' files (GetOptions); the store keeps the file's name.
        SettingRow custom = Choice(CustomShader, Keys::kCustomShader, MenuSection::Display,
                                   RowKind::Dropdown, "Custom Shader",
                                   "Picks a RetroArch .slang or .slangp shader file.", 0,
                                   Scope::PerGame, {});
        custom.shown_with = Shader;
        custom.shown_value = static_cast<double>(Post::PostShaderId::Custom);
        rows.push_back(std::move(custom));
        SettingRow strength = Slider(ShaderStrength, Keys::kShaderStrength, MenuSection::Display,
                                     "Shader Strength",
                                     "How strongly the shader shows over the picture.",
                                     Keys::kShaderStrengthDefault, Scope::PerGame, 0, 100, 5, "%",
                                     0);
        strength.shown_if = [](const SettingState& state) {
            const auto id = static_cast<Post::PostShaderId>(std::lround(state.Get(Shader)));
            return id != Post::PostShaderId::Off && id != Post::PostShaderId::Custom;
        };
        rows.push_back(std::move(strength));
        SettingRow curvature = Slider(CrtCurvature, Keys::kCrtCurvature, MenuSection::Display,
                                      "CRT Curvature", "How curved the CRT screen looks.",
                                      Keys::kCrtCurvatureDefault, Scope::PerGame, 0, 100, 5, "%",
                                      0);
        curvature.shown_if = [](const SettingState& state) {
            return Post::UsesCurvature(
                static_cast<Post::PostShaderId>(std::lround(state.Get(Shader))));
        };
        rows.push_back(std::move(curvature));
        // PSXR diorama: Azahar's row, last of the block; under Custom too, which PSXR draws there.
        // It comes and goes with the Diorama's rows (Layer Separation, 3D Style, DioramaShown).
        SettingRow in_layers =
            Row(DioramaShader, Keys::kDioramaShader, MenuSection::Display, RowKind::Switch,
                "Shader in Diorama", "Runs the screen shader on each layer.", Stored::Bool,
                Keys::kDioramaShaderDefault ? 1.0 : 0.0, Scope::PerGame);
        in_layers.shown_with = LayerSeparation;
        in_layers.shown_value = 0;
        in_layers.shown_unless = true;
        in_layers.also_shown_with = StereoStyle;
        in_layers.also_shown_value = Keys::kStereoStyleDiorama;
        in_layers.shown_if = [](const SettingState& state) {
            return static_cast<Post::PostShaderId>(std::lround(state.Get(Shader))) !=
                   Post::PostShaderId::Off;
        };
        rows.push_back(std::move(in_layers));
    }

    // PSXR next-picture: Settings, General and per game, as Azahar's (tab_menu.cpp, PerGameSetting)
    rows.push_back(Choice(Background, Keys::kBackground, MenuSection::General,
                          RowKind::Segmented, "Background", "What shows behind the screen.",
                          Keys::kBackgroundBlack, Scope::PerGame,
                          {{"Black", Keys::kBackgroundBlack, {}},
                           {"Passthrough", Keys::kBackgroundPassthrough, {}},
                           {"Chroma Key", Keys::kBackgroundChromaKey, {}}}));
    {
        SettingRow key = Choice(KeyColor, Keys::kKeyColor, MenuSection::General,
                                RowKind::Segmented, "Key Colour",
                                "The colour Virtual Desktop or OBS removes to show your room.",
                                Keys::kKeyColorGreen, Scope::PerGame,
                                {{"Green", Keys::kKeyColorGreen, {}},
                                 {"Blue", Keys::kKeyColorBlue, {}},
                                 {"Magenta", Keys::kKeyColorMagenta, {}}});
        key.shown_with = Background;
        key.shown_value = Keys::kBackgroundChromaKey;
        rows.push_back(std::move(key));
    }

    // ---- PSXR next-rows: Azahar VR's Show Controllers and Controllers in Front of Screen
    // (Controls, under Face Buttons; per game, as Azahar's). The controllers' drawing is the
    // window lane's; PSXR has one screen, so Controllers in Front is Off or Both here. ----
    rows.push_back(Row(ShowControllers, Keys::kShowControllers, MenuSection::Buttons,
                       RowKind::Switch, "Show Controllers", "Shows the controllers in VR.",
                       Stored::Bool, Keys::kShowControllersDefault ? 1.0 : 0.0, Scope::PerGame));
    {
        SettingRow front = Choice(
            ControllersInFront, Keys::kControllersInFront, MenuSection::Buttons,
            RowKind::Segmented, "Controllers in Front of Screen",
            "Shows the controllers in front of a screen when they are nearer to you than it.",
            Keys::kControllersInFrontDefault, Scope::PerGame,
            {{"Off", 0, "The screens and menus always cover the controllers."},
             {"Primary", 1, "In front of the Primary Screen only."},
             {"Secondary", 2, "In front of the Secondary Screen only."},
             {"Both", 3, "In front of either screen."}});
        front.shown_with = ShowControllers;
        front.shown_value = 1.0;
        rows.push_back(std::move(front));
    }
    // ---- The Stats tab: Azahar VR's Show Stats and Stats Position (global). The panel itself
    // is the window lane's. ----
    rows.push_back(Row(ShowStats, Keys::kShowStats, MenuSection::Stats, RowKind::Switch,
                       "Show Stats", "Shows the stats while you play.", Stored::Bool,
                       Keys::kShowStatsDefault ? 1.0 : 0.0, Scope::Global));
    rows.push_back(Choice(StatsPosition, Keys::kStatsPosition, MenuSection::Stats,
                          RowKind::Segmented, "Stats Position",
                          "Where the stats show: in front of you, or on your left wrist.",
                          Keys::kStatsPositionDefault, Scope::Global,
                          {{"In Front", Keys::kStatsInFront, {}},
                           {"On Wrist", Keys::kStatsOnWrist, {}}}));
    rows.push_back(Choice(WristSide, Keys::kWristSide, MenuSection::Stats, RowKind::Segmented,
                          "Wrist Side",
                          "Where wrist displays sit: on the back of your wrist, or on the inside.",
                          Keys::kWristSideDefault, Scope::Global,
                          {{"Back", 0, {}}, {"Inside", 1, {}}}));

    // ---- Edit Controls' own row, at the start of its bar (Boto VR's, f0bafa0d4d) ----
    rows.push_back(Row(ShareButtons, Keys::kShareButtons, MenuSection::EditControls,
                       RowKind::Switch, "Share Buttons",
                       "Lets one button press several controls instead of swapping them.",
                       Stored::Bool, Keys::kShareButtonsDefault ? 1.0 : 0.0, Scope::Global));

    // ---- PSXR desktop: the Qt VR page's top rows (owner 2026-12-09; Flat 3D's wording a draft) ----
    rows.push_back(Row(Flat, Keys::kFlat, MenuSection::Desktop, RowKind::Switch, "Flat",
                       "Shows the game in the window, without the headset.", Stored::Bool,
                       Keys::kFlatDefault ? 1.0 : 0.0, Scope::Global));
    rows.push_back(Choice(
        Flat3D, Keys::kFlat3D, MenuSection::Desktop, RowKind::Segmented, "Flat 3D",
        "Shows both eyes' pictures side by side in the window, for 3D TVs, 3D glasses or "
        "cross-eyed viewing.",
        Keys::kFlat3DDefault, Scope::Global,
        {{"Off", Keys::kFlat3DOff, {}},
         {"Side-by-Side", Keys::kFlat3DSideBySide, "Each eye's picture at full width."},
         {"Half Side-by-Side", Keys::kFlat3DHalfSideBySide,
          "Each eye's picture squeezed to half width, for 3D TVs."}}));
    {
        SettingRow swap = Row(FlatSwapEyes, Keys::kFlatSwapEyes, MenuSection::Desktop,
                              RowKind::Switch, "Swap Eyes",
                              "Puts the left eye's picture on the right, for cross-eyed viewing.",
                              Stored::Bool, Keys::kFlatSwapEyesDefault ? 1.0 : 0.0, Scope::Global);
        swap.shown_with = Flat3D; // shown while Flat 3D is on
        swap.shown_value = Keys::kFlat3DOff;
        swap.shown_unless = true;
        rows.push_back(std::move(swap));
    }

    // PSXR next-picture: Azahar VR's Black Frame Insertion (tab_menu.cpp: the Graphics section's
    // last row; Azahar never locks it, PSXR does while it can't do anything (BfiLock, owner); the
    // tooltip is a draft: PSXR has no Off and Wide modes nor a Primary screen, and its Immersive
    // is a projection layer, which Azahar's never flashes).
    rows.push_back(Row(MotionClarityNormal, Keys::kMotionClarityNormal, MenuSection::Display,
                       RowKind::Switch, "Black Frame Insertion",
                       "Experimental. Adds a black frame after each picture on the screen for "
                       "clearer motion. Not in Immersive Mode. May flicker. Needs a 120 Hz display.",
                       Stored::Bool, Keys::kMotionClarityNormalDefault ? 1.0 : 0.0, Scope::PerGame));

    // PSXR next-scale: Azahar VR's World Scale (tab_menu.cpp: Settings, Immersive, a slider over
    // kWorldScaleStops, 100% by default, per game; immersive_names.h's label and tooltip). After
    // Immersive Mode (the sort keeps a section's order). The grip keeps an exact value between
    // the stops (the slider shows the nearest, FormatValue the whole percent).
    {
        namespace Names = FrameXr::Immersive::Names;
        SettingRow world = Slider(WorldScale, Keys::kWorldScale, MenuSection::Immersive,
                                  Names::kWorldScale, Names::WorldScaleTip(false),
                                  Keys::kWorldScaleDefault, Scope::PerGame, Names::kWorldScaleMin,
                                  Names::kWorldScaleMax, 1, "%", 0);
        for (const float stop : Names::kWorldScaleStops) {
            world.options.push_back({Names::WorldScaleText(stop), stop, {}});
        }
        rows.push_back(std::move(world));
    }

    // Azahar VR's 3D Depth of its Full modes, on the Qt page as in Azahar's window (its tooltip names
    // those modes: a draft); on the VR menu it is the 3D Depth row (menu_rows.cpp SettingOf).
    {
        namespace Names = FrameXr::Immersive::Names;
        SettingRow depth = Slider(ImmersiveDepth, Keys::kImmersiveDepth, MenuSection::Immersive,
                                  Names::kImmersiveDepth,
                                  "How deep the 3D looks in Immersive. At 100%, the farthest scenery is "
                                  "at infinity.",
                                  Keys::kImmersiveDepthDefault, Scope::PerGame, 0, 100, 5, "%", 0);
        depth.zero_label = "Off";
        depth.shown_if = [](const SettingState& state) {
            return !state.three_d.known || state.three_d.immersive_eyes;
        };
        rows.push_back(std::move(depth));
    }

    // Azahar VR's Horizontal and Vertical Scale: only where the picture is a window of the game's own.
    {
        namespace L = FrameXr::Immersive::Layout;
        namespace Names = FrameXr::Immersive::Names;
        const auto scale = [&](SettingId id, const char* key, const char* label, const char* tooltip) {
            SettingRow row = Slider(id, key, MenuSection::Immersive, label, tooltip,
                                    Keys::kImmersiveScaleDefault, Scope::PerGame, -L::kMaxScalePercent,
                                    L::kMaxScalePercent, L::kScaleStepPercent, "%", 0);
            row.shown_if = [](const SettingState& state) {
                return !state.three_d.known || state.three_d.immersive_window;
            };
            rows.push_back(std::move(row));
        };
        scale(ImmersiveScaleX, Keys::kImmersiveScaleX, Names::kHorizontalScale,
              "Makes the screen wider or narrower.");
        scale(ImmersiveScaleY, Keys::kImmersiveScaleY, Names::kVerticalScale, Names::kVerticalScaleTip);
    }

    // PSXR n-immersive: Azahar VR's Camera Pullback (tab_menu.cpp, the label its own; Azahar's tooltip
    // names its Full modes, so these three are drafts) and HUD Spacing (immersive_names.h). A core
    // without the option has no row.
    {
        namespace Names = FrameXr::Immersive::Names;
        namespace Hud = VideoCore::HudSpacing;
        SettingRow pullback = Slider(CameraPullback, Keys::kCameraPullback, MenuSection::Immersive,
                                     "Camera Distance", "Moves the camera closer or farther in Immersive.",
                                     Keys::kCameraPullbackDefault, Scope::PerGame,
                                     Keys::kCameraPullbackMin, Keys::kCameraPullbackMax, 5, " cm", 0);
        pullback.shown_if = [](const SettingState& state) {
            return !state.three_d.known || state.three_d.camera_pullback;
        };
        rows.push_back(std::move(pullback));
        const auto spacing = [&](SettingId id, const char* key, const char* label, const char* tooltip) {
            SettingRow row = Slider(id, key, MenuSection::Immersive, label, tooltip, Keys::kHudSpacingDefault,
                                    Scope::PerGame, Hud::kMinSpacing, Hud::kMaxSpacing, 1, "%", 0);
            row.shown_if = [](const SettingState& state) {
                return !state.three_d.known || state.three_d.hud_spacing;
            };
            rows.push_back(std::move(row));
        };
        spacing(HudSpacingX, Keys::kHudSpacingX, Names::kHudSpacingHorizontal,
                "Experimental. In Immersive, lower brings the game's HUD in from the sides, closer into "
                "view; higher spreads it out. 100% is the game's own.");
        spacing(HudSpacingY, Keys::kHudSpacingY, Names::kHudSpacingVertical,
                "Experimental. In Immersive, lower brings the game's HUD in from above and below, closer "
                "into view; higher spreads it out. 100% is the game's own.");
    }

    return rows;
}

const std::vector<SettingRow>& Rows() {
    static const std::vector<SettingRow> rows = [] {
        std::vector<SettingRow> made = MakeRows();
        // By section, in the order above within one.
        std::stable_sort(made.begin(), made.end(), [](const SettingRow& a, const SettingRow& b) {
            return a.section < b.section;
        });
        return made;
    }();
    return rows;
}

SettingValue ToStored(const SettingRow& row, double value) {
    switch (row.stored) {
    case Stored::Bool:
        return value != 0.0;
    case Stored::Int:
        return static_cast<int64_t>(std::llround(value));
    case Stored::Name: { // the word of the option value (0, 1, 2...)
        const auto i = static_cast<std::size_t>(std::max<long long>(0, std::llround(value)));
        return row.names.empty() ? std::string{} : row.names[std::min(i, row.names.size() - 1)];
    }
    case Stored::Double:
        break;
    }
    return value;
}

/// Stored::Name: the option value of a stored word (-1: none).
double FromName(const SettingRow& row, const std::string& name) {
    for (std::size_t i = 0; i < row.names.size(); i++) {
        if (row.names[i] == name) {
            return static_cast<double>(i);
        }
    }
    return -1.0;
}

bool ReadNumber(const SettingsStore& store, const std::string& key, double* out) {
    SettingValue v;
    if (!store.Get(key, &v)) {
        return false;
    }
    if (const bool* b = std::get_if<bool>(&v)) {
        *out = *b ? 1.0 : 0.0;
    } else if (const int64_t* i = std::get_if<int64_t>(&v)) {
        *out = static_cast<double>(*i);
    } else if (const double* d = std::get_if<double>(&v)) {
        *out = *d;
    } else if (const auto comma = CommaNumber(std::get<std::string>(v))) {
        *out = *comma;
    } else {
        return false;
    }
    return true;
}

/// PSXR diorama: a Diorama row (Layer Separation and the rows under it).
bool IsDioramaRow(SettingId id) {
    switch (id) {
    case SettingId::LayerSeparation:
    case SettingId::StereoStyle:
    case SettingId::LayerDominantEye:
    case SettingId::LayerThickness:
    case SettingId::DioramaShadows:
    case SettingId::AutoDepth:
    case SettingId::InvertDepth:
    case SettingId::EdgeFill:
    case SettingId::DioramaShader:
        return true;
    default:
        return false;
    }
}

/// PSXR diorama: Dominant Eye shows once. Under 3D Style Stereo Screen while a 2D game's layers
/// use it (Azahar's place); host3d's row in the 3D block otherwise.
bool DioramaShown(const SettingRow& row, const SettingState& state) {
    // A 3D game has no layers: its 3D rows are there instead (menu_settings_3d.cpp ThreeDShown).
    if (state.three_d.known && state.three_d.has_3d && IsDioramaRow(row.id)) {
        return false;
    }
    const bool layer_eye = state.layers_ok && state.Get(SettingId::LayerSeparation) != 0.0 &&
                           state.Get(SettingId::StereoStyle) == Keys::kStereoStyleScreen;
    if (row.id == SettingId::LayerDominantEye) {
        return layer_eye;
    }
    if (row.id == SettingId::DominantEye) {
        return !layer_eye;
    }
    return true;
}

/// PSXR diorama: only a 2D game whose core hands over its layers. 3D Depth has no say: Layer
/// Separation is how strong a 2D game's 3D is, and 0 turns it off.
Lock DioramaLock(const SettingRow& row, const SettingState& state) {
    if (!IsDioramaRow(row.id)) {
        return Lock::None;
    }
    if (!state.layers_ok) {
        return state.game_3d ? Lock::Game3D : Lock::NoLayers;
    }
    return Lock::None;
}

/// Black Frame Insertion while it can't do anything (session.cpp: not with a projection layer,
/// Frame Generation, or a display rate it can't flash at). Refresh Rate's Auto goes to 120 Hz
/// because it is on, so under Auto the rate of the moment is no reason to lock it.
Lock BfiLock(const SettingState& state) {
    // Immersive Mode: never locked, as Azahar's Motion Clarity in its Full modes (the owner,
    // 2026-12-17: Immersive locked too many rows); it takes effect on the screen.
    if (state.layers_ok && state.Get(SettingId::LayerSeparation) != 0.0 &&
        state.Get(SettingId::StereoStyle) == Keys::kStereoStyleDiorama) {
        return Lock::DioramaOn;
    }
    if (state.Get(SettingId::FrameGen) != 0.0 &&
        (state.lossless_dll || FrameGen::LosslessDllFound())) {
        return Lock::FrameGenOn;
    }
    if (state.bfi_uneven_hz > 0) {
        const unsigned at_120 = 1u << (kRefreshRates.size() - 1);
        if ((state.refresh_rates & at_120) == 0) {
            return Lock::No120Hz;
        }
        const int rate = static_cast<int>(state.Get(SettingId::RefreshRate));
        if (rate != 1 && rate != kRefreshRates.back()) { // not Auto, nor 120 Hz on its way
            return Lock::NotAt120Hz;
        }
    }
    return Lock::None;
}

} // namespace

MenuTab TabOf(MenuSection section) {
    switch (section) {
    case MenuSection::Screen:
        return MenuTab::Position;
    case MenuSection::Buttons:
    case MenuSection::EditControls:
        return MenuTab::Controls;
    case MenuSection::Desktop:
        return MenuTab::Main; // PSXR desktop: Main has no settings list, so the VR menu never shows it
    case MenuSection::Stats:
        return MenuTab::Stats;
    case MenuSection::General:
    case MenuSection::Display:
    case MenuSection::Immersive:
    case MenuSection::Count:
        break;
    }
    return MenuTab::Settings;
}

std::vector<MenuSection> SectionsOf(MenuTab tab) {
    std::vector<MenuSection> out;
    for (int i = 0; i < static_cast<int>(MenuSection::Count); ++i) {
        if (TabOf(static_cast<MenuSection>(i)) == tab) {
            out.push_back(static_cast<MenuSection>(i));
        }
    }
    return out;
}

const char* SectionName(MenuSection section) {
    switch (section) {
    case MenuSection::Screen:
        return "Screen";
    case MenuSection::Buttons:
        return "Buttons";
    case MenuSection::General:
        return "General";
    case MenuSection::Display:
        return "Graphics";
    case MenuSection::Immersive:
        return "Immersive";
    case MenuSection::EditControls:
        return "Edit Controls";
    case MenuSection::Desktop:
        return "Flat";
    case MenuSection::Stats:
        return "Stats";
    case MenuSection::Count:
        break;
    }
    return "";
}

uint8_t ConsoleBit(Console console) {
    switch (console) {
    case Console::PS1:
        return Consoles::PS1;
    case Console::PS2:
        return Consoles::PS2;
    case Console::PSP:
        return Consoles::PSP;
    case Console::None:
        break;
    }
    return 0;
}

Console ConsoleFromName(const std::string& name) {
    if (name == "PS1") {
        return Console::PS1;
    }
    if (name == "PS2") {
        return Console::PS2;
    }
    if (name == "PSP") {
        return Console::PSP;
    }
    return Console::None;
}

SettingId InternalResolutionRow(Console console) {
    switch (console) {
    case Console::PS1:
        return SettingId::InternalResolutionPs1;
    case Console::PS2:
        return SettingId::InternalResolutionPs2;
    case Console::PSP:
        return SettingId::InternalResolutionPsp;
    case Console::None:
        break;
    }
    return SettingId::None;
}

SettingId TextureFilterRow(Console console) {
    switch (console) {
    case Console::PS1:
        return SettingId::TextureFilterPs1;
    case Console::PS2:
        return SettingId::TextureFilterPs2;
    case Console::PSP:
        return SettingId::TextureFilterPsp;
    case Console::None:
        break;
    }
    return SettingId::None;
}

const std::vector<SettingRow>& GetSettingRows() {
    return Rows();
}

const SettingRow& GetSettingRow(SettingId id) {
    for (const SettingRow& row : Rows()) {
        if (row.id == id) {
            return row;
        }
    }
    static const SettingRow none;
    return none;
}

const SettingRow* FindSettingRow(const std::string& key) {
    for (const SettingRow& row : Rows()) {
        if (row.key == key) {
            return &row;
        }
    }
    return nullptr;
}

double SettingState::Get(SettingId id) const {
    if (id == SettingId::None) {
        return 0.0;
    }
    const bool game = scope == Scope::PerGame && has_game;
    return game ? values.game[Index(id)] : values.global[Index(id)];
}

void SettingState::Set(SettingId id, double value) {
    if (id == SettingId::None) {
        return;
    }
    const SettingRow& row = GetSettingRow(id);
    if (scope == Scope::PerGame && has_game && row.scope == Scope::PerGame) {
        values.game[Index(id)] = value;
        values.own.set(Index(id));
    } else {
        values.global[Index(id)] = value;
        if (!values.own.test(Index(id))) {
            values.game[Index(id)] = value;
        }
    }
}

bool IsShown(const SettingRow& row, const SettingState& state) {
    if (state.console != Console::None && (row.consoles & ConsoleBit(state.console)) == 0) {
        return false;
    }
    const uint8_t profile =
        state.profile == Profile::Frame ? Profiles::Frame : Profiles::Quest;
    if ((row.profiles & profile) == 0) {
        return false;
    }
    if (row.shown_with != SettingId::None &&
        (state.Get(row.shown_with) != row.shown_value) == !row.shown_unless) {
        return false;
    }
    if (row.also_shown_with != SettingId::None &&
        state.Get(row.also_shown_with) != row.also_shown_value) {
        return false; // PSXR diorama
    }
    if (row.shown_if && !row.shown_if(state)) { // PSXR shaders
        return false;
    }
    return ThreeDShown(row, state) && DioramaShown(row, state);
}

std::vector<const SettingRow*> GetRows(MenuSection section, const SettingState& state) {
    std::vector<const SettingRow*> out;
    for (const SettingRow& row : Rows()) {
        if (row.section == section && IsShown(row, state)) {
            out.push_back(&row);
        }
    }
    return out;
}

Lock GetLock(const SettingRow& row, const SettingState& state) {
    if (row.kind == RowKind::Header) {
        return Lock::None;
    }
    if (row.id == SettingId::ImportLosslessDll) { // PSXR frame gen: an action, for every game
        return Lock::None;
    }
    if (state.scope == Scope::PerGame && row.scope == Scope::Global) {
        return Lock::GlobalOnly;
    }
    if (state.scope == Scope::PerGame && !state.has_game) {
        return Lock::NoGame;
    }
    if (row.id == SettingId::ScreenCurve && !state.can_curve) {
        return Lock::CannotCurve;
    }
    if (const Lock lock = DioramaLock(row, state); lock != Lock::None) {
        return lock;
    }
    if (row.id == SettingId::MotionClarityNormal) {
        return BfiLock(state);
    }
    if (const Lock lock = Foveation::RowLock(row, state); lock != Lock::None) { // PSXR foveation
        return lock;
    }
    if ((row.id == SettingId::ImmersiveMode || row.id == SettingId::GameType) && !state.has_game) {
        return Lock::NoGame; // a game's own choice: nothing to set without one
    }
    // PSXR next-scale: World Scale is Immersive's (Azahar's FullOnly: its Full modes'): a game
    // without Immersive, one whose Immersive has no scale (a PS2 game without its camera's units
    // a metre), and Immersive Mode Off each say so.
    // PSXR n-immersive: Camera Pullback (centimetres need the scale too) and HUD Spacing the same way.
    const bool spacing = row.id == SettingId::HudSpacingX || row.id == SettingId::HudSpacingY;
    const bool window = row.id == SettingId::ImmersiveScaleX || row.id == SettingId::ImmersiveScaleY;
    const bool depth = row.id == SettingId::ImmersiveDepth;
    if (row.id == SettingId::WorldScale || row.id == SettingId::CameraPullback || spacing || window || depth) {
        if (state.three_d.known) {
            if (state.has_game && !state.three_d.immersive_ok) {
                return Lock::NoImmersive;
            }
            if (window) {
                if (!state.three_d.immersive_window_sizes) {
                    return Lock::NoWindowSize;
                }
            } else if (depth) {
                // each eye has its own picture, or the row isn't there
            } else if (spacing ? !state.three_d.immersive_eyes : !state.three_d.world_scale) {
                return spacing ? Lock::NoHudSpacing : Lock::NoWorldScale;
            }
        }
        if (!ImmersiveOn(state)) {
            return Lock::ImmersiveOff;
        }
    }
    // PSXR shaders: the shader, Super Resolution and Frame Generation run on the screen modes
    // only, but are never locked in Immersive (Azahar's rows that do nothing in its Full modes
    // aren't either; the owner, 2026-12-17: Immersive locked too many rows). Their values wait for
    // the screen.
    // PSXR frame gen: nothing to run until the player's Lossless.dll is found (Azahar's note).
    // The state's flag (read when the menu refreshes), else the probe's answer now: a probe that
    // finishes or an import while the menu is open unlocks it at the next layout.
    if (row.id == SettingId::FrameGen && !state.lossless_dll && !FrameGen::LosslessDllFound()) {
        return Lock::NoLosslessDll;
    }
    return ThreeDLock(row, state);
}

std::string ExplainLock(Lock lock) {
    switch (lock) {
    case Lock::GlobalOnly:
        return "The same for every game: change it under Global.";
    case Lock::NoGame:
        return "Per-Game values need a running game.";
    case Lock::CannotCurve:
        return "This headset's runtime can't curve the screen.";
    case Lock::NoImmersive:
        return "This game has no Immersive yet.";
    case Lock::PadModeLocked: // PSXR next-rows, draft
        return "This game keeps the controller in its mode.";
    case Lock::No3D:
    case Lock::Not3DMode:
    case Lock::ConversionOff:
        return ExplainThreeDLock(lock);
    case Lock::NoLayers: // PSXR diorama, draft
        return "This game's core doesn't hand over its layers yet.";
    case Lock::Game3D: // PSXR diorama, draft
        return "The Diorama is for 2D games; this one is 3D.";
    case Lock::NoScreen: // PSXR shaders; the owner's wording (2026-12-09)
        return "Turn off Immersive Mode to change it.";
    case Lock::NoLosslessDll: // PSXR frame gen: Azahar's note on the row, draft
        return "Missing Lossless.dll";
    case Lock::CannotFoveate: // PSXR foveation; the owner's wording (2026-12-09)
        return Foveation::kCannotFoveate;
    case Lock::ImmersiveOff: // PSXR next-scale, draft (NoScreen's the other way round)
        return "Turn on Immersive Mode to change it.";
    case Lock::NoWorldScale: // PSXR next-scale, draft
        return "This game's Immersive has no world scale yet.";
    case Lock::NoWindowSize: // draft
        return "This game's Immersive screen can't be resized yet.";
    case Lock::NoHudSpacing: // PSXR n-immersive, draft
        return "This game's HUD can't be moved in Immersive yet.";
    case Lock::DioramaOn: // these four: Black Frame Insertion's, drafts
        return "Set 3D Style to Stereo Screen to change it.";
    case Lock::FrameGenOn:
        return "Turn off Frame Generation to change it.";
    case Lock::NotAt120Hz:
        return "Set Refresh Rate to Auto or 120 Hz to change it.";
    case Lock::No120Hz:
        return "This headset's display doesn't run at 120 Hz.";
    case Lock::Hardcore: // PSXR achievements, draft (achievement_words.h kLockedByHardcore)
        return "Off in Hardcore Mode.";
    case Lock::None:
        break;
    }
    return {};
}

std::vector<SettingOption> GetOptions(const SettingRow& row, const SettingState& state) {
    std::vector<SettingOption> options = row.options;
    // PSXR shaders: the console's choices (Azahar's ShadersFor), and the shader folders' files.
    if (row.id == SettingId::Shader) {
        const char* name = state.console == Console::PS1   ? "PS1"
                           : state.console == Console::PS2 ? "PS2"
                           : state.console == Console::PSP ? "PSP"
                                                           : "";
        options.clear();
        for (const Post::PostShaderId id : Post::ShadersFor(name)) {
            options.push_back({Post::ShaderLabel(id), static_cast<double>(id), {}});
        }
    }
    if (row.id == SettingId::CustomShader) {
        options.push_back({"None", 0.0, {}}); // draft
        const std::vector<std::string> files = Post::CustomShaderFiles();
        for (std::size_t i = 0; i < files.size(); i++) {
            options.push_back({files[i], static_cast<double>(i + 1), {}});
        }
    }
    if (row.id == SettingId::ImportLosslessDll) { // PSXR frame gen: the files it can import
        const std::vector<std::string> files = FrameGen::ImportChoices();
        for (std::size_t i = 0; i < files.size(); i++) {
            options.push_back({FrameGen::ShownPath(files[i]), static_cast<double>(i), {}});
        }
        if (files.empty()) {
            options.push_back({"No .dll Files", -1.0, {}}); // Azahar's browser, draft
        }
    }
    if (row.id == SettingId::Background && !state.passthrough_ok) {
        std::erase_if(options, [](const SettingOption& o) {
            return o.value == Keys::kBackgroundPassthrough;
        });
    }
    ThreeDOptions(row, state, &options);
    return options;
}

int FindOption(const std::vector<SettingOption>& options, double value) {
    for (std::size_t i = 0; i < options.size(); ++i) {
        if (std::abs(options[i].value - value) < 1e-6) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

float SliderFraction(const SettingRow& row, double value) {
    if (!row.options.empty()) {
        // Stops: the nearest one's place.
        std::size_t best = 0;
        for (std::size_t i = 1; i < row.options.size(); ++i) {
            if (std::abs(row.options[i].value - value) < std::abs(row.options[best].value - value)) {
                best = i;
            }
        }
        return row.options.size() < 2
                   ? 0.0f
                   : static_cast<float>(best) / static_cast<float>(row.options.size() - 1);
    }
    if (row.maximum <= row.minimum) {
        return 0.0f;
    }
    return static_cast<float>(
        std::clamp((value - row.minimum) / (row.maximum - row.minimum), 0.0, 1.0));
}

double SliderValue(const SettingRow& row, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (!row.options.empty()) {
        const auto i = static_cast<std::size_t>(
            std::lround(t * static_cast<float>(row.options.size() - 1)));
        return row.options[std::min(i, row.options.size() - 1)].value;
    }
    double v = row.minimum + (row.maximum - row.minimum) * t;
    if (row.step > 0.0) {
        v = row.minimum + std::round((v - row.minimum) / row.step) * row.step;
    }
    return std::clamp(v, row.minimum, row.maximum);
}

std::string FormatValue(const SettingRow& row, double value) {
    if (row.id == SettingId::ImportLosslessDll) { // PSXR frame gen: Azahar's Browse value
        return "Browse...";
    }
    if (row.id == SettingId::CustomShader) { // PSXR shaders
        const std::string name = Post::CustomShaderName(static_cast<int>(std::lround(value)));
        return name.empty() ? "None" : name;
    }
    if (!row.zero_label.empty() && value <= row.minimum) {
        return row.zero_label;
    }
    if (row.id == SettingId::CameraPullback) { // PSXR n-immersive: as the VR menu's (tab_menu.cpp SliderText)
        char metres[24];
        std::snprintf(metres, sizeof(metres), value > 0.0 ? "+%.2f m" : "%.2f m", value / 100.0);
        return std::abs(value) < 0.5 ? "Off" : metres;
    }
    const int option = FindOption(row.options, value);
    if (option >= 0) {
        return row.options[static_cast<std::size_t>(option)].label;
    }
    char text[48];
    std::snprintf(text, sizeof(text), "%.*f%s", row.decimals, value, row.unit.c_str());
    return text;
}

int CountOwnValues(MenuSection section, const SettingState& state) {
    int count = 0;
    for (const SettingRow* row : GetRows(section, state)) {
        if (row->scope == Scope::PerGame && state.values.own.test(Index(row->id))) {
            ++count;
        }
    }
    return count;
}

std::string DescribeOwnValues(int count) {
    if (count == 0) {
        return "Nothing on this tab is set for this game.";
    }
    return count == 1 ? "1 setting on this tab is this game's own."
                      : std::to_string(count) + " settings on this tab are this game's own.";
}

void SetDefaults(SettingsStore& store) {
    for (const SettingRow& row : Rows()) {
        if (row.key.empty()) { // PSXR frame gen: an action row
            continue;
        }
        if (row.id == SettingId::CustomShader) { // PSXR shaders: a file name
            store.SetDefault(row.key, std::string{});
            continue;
        }
        if (row.key.empty()) {
            continue; // a header
        }
        store.SetDefault(row.key, ToStored(row, row.default_value));
    }
}

SettingValues ReadSettings(const SettingsStore& store, const std::string& game) {
    SettingValues out;
    for (const SettingRow& row : Rows()) {
        const std::size_t i = Index(row.id);
        if (row.key.empty()) { // PSXR frame gen: an action row
            continue;
        }
        if (row.id == SettingId::CustomShader) { // PSXR shaders: the file's name, as its number
            out.global[i] = out.game[i] = Post::CustomShaderNumber(store.GetString(row.key, ""));
            SettingValue v;
            if (!game.empty() && store.Get(PerGameKey(row.key, game), &v) &&
                std::holds_alternative<std::string>(v)) {
                out.game[i] = Post::CustomShaderNumber(std::get<std::string>(v));
                out.own.set(i);
            }
            continue;
        }
        if (row.stored == Stored::Name) { // PSXR next-rows: a word (Fast Forward Audio)
            SettingValue v;
            double global = row.default_value;
            if (store.Get(row.key, &v) && std::holds_alternative<std::string>(v)) {
                const double at = FromName(row, std::get<std::string>(v));
                global = at >= 0.0 ? at : global;
            }
            out.global[i] = out.game[i] = global;
            if (!game.empty() && row.scope == Scope::PerGame &&
                store.Get(PerGameKey(row.key, game), &v) && std::holds_alternative<std::string>(v)) {
                const double at = FromName(row, std::get<std::string>(v));
                if (at >= 0.0) {
                    out.game[i] = at;
                    out.own.set(i);
                }
            }
            continue;
        }
        double global = row.default_value;
        if (row.id == SettingId::ImmersiveMode) { // the game's own only: both scopes show it
            global = ImmersiveModeOn(store, game) ? 1.0 : 0.0;
        } else if (row.id == SettingId::GameType) { // the same
            global = GameTypeOf(store, game);
        } else {
            ReadNumber(store, row.key, &global);
        }
        out.global[i] = global;
        out.game[i] = global;
        double own = 0.0;
        if (!game.empty() && row.scope == Scope::PerGame &&
            ReadNumber(store, PerGameKey(row.key, game), &own)) {
            out.game[i] = own;
            out.own.set(i);
        }
    }
    return out;
}

void WriteSetting(SettingsStore& store, SettingId id, double value, Scope scope,
                  const std::string& game) {
    const SettingRow& row = GetSettingRow(id);
    if (row.id == SettingId::None || row.key.empty()) { // PSXR frame gen: an action row
        return;
    }
    // PSXR shaders: Custom Shader keeps the file's name.
    const SettingValue stored =
        row.id == SettingId::CustomShader
            ? SettingValue{Post::CustomShaderName(static_cast<int>(std::lround(value)))}
            : ToStored(row, value);
    const double before = DoubleFor(store, scope == Scope::PerGame ? game : std::string(), row.key.c_str(),
                                    row.default_value);
    if (row.id == SettingId::ImmersiveMode || row.id == SettingId::GameType) {
        // Immersive Mode is a game's own choice, never a value for every game: a game that was
        // never given it starts on the screen (owner, 2026-12-17). Global scope writes the game's too.
        if (!game.empty()) {
            store.Set(PerGameKey(row.key, game), stored);
        }
    } else if (scope == Scope::PerGame && row.scope == Scope::PerGame && !game.empty()) {
        store.Set(PerGameKey(row.key, game), stored);
    } else if (scope == Scope::Global) {
        store.Set(row.key, stored);
    }
    Foveation::AfterWrite(store, id, value, scope, game); // PSXR foveation: a level's rings
    AfterThreeDWrite(store, id, value, before, scope, game); // 3D Conversion's last kind, 3D Depth turns it on
}

void UseGlobalValues(SettingsStore& store, MenuSection section, const std::string& game) {
    if (game.empty()) {
        return;
    }
    for (const SettingRow& row : Rows()) {
        if (row.section == section && row.scope == Scope::PerGame && !row.key.empty()) {
            store.Erase(PerGameKey(row.key, game));
        }
    }
}

} // namespace PSXR::VR::UI
