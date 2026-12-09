// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR shaders: the CPU half of the post-process pass (Azahar VR has unit tests only for its
// Super Resolution helpers; these are new, in the same spirit): the output size rule and PSXR's
// whole-pixel step, the console scale, the .slangp parser, the .slang splitter and packer, every
// curated shader and every shipped .slang compiling to SPIR-V (with #include), the Custom Shader
// file list, and the menu rows (shown, locked, the file name stored).

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "vr/menu/menu_settings.h"
#include "vr/post/glsl_compile.h"
#include "vr/post/post_shaders.h"
#include "vr/post/shader_files.h"
#include "vr/settings_keys.h"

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

using namespace PSXR::VR;
using namespace PSXR::VR::Post;
using Size = std::pair<uint32_t, uint32_t>;

const std::filesystem::path kSlang = PSXR_SLANG_DIR;

std::filesystem::path TempDir(const char* name) {
    const auto dir = std::filesystem::temp_directory_path() / ("psxr-post-test-" + std::string(name));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

void Write(const std::filesystem::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary) << text;
}

std::string Read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

void OutputSizes() {
    g_name = "output size";
    using enum PostShaderId;
    CHECK(PostProcessOutputSize(320, 240, 640, 480, Off) == Size(640, 480));
    // 4x native, at least the source.
    CHECK(PostProcessOutputSize(320, 240, 640, 480, CrtPi) == Size(1280, 960));
    CHECK(PostProcessOutputSize(320, 240, 1600, 1200, CrtPi) == Size(1600, 1200));
    // Azahar's 1600x1200 cap: PS2 640x448 at 4x is 2560x1792, times 0.625.
    CHECK(PostProcessOutputSize(640, 448, 1280, 896, CrtGeom) == Size(1600, 1120));
    // PSP 480x272: 1920x1088 times 0.8333.
    CHECK(PostProcessOutputSize(480, 272, 960, 544, Lcd3x) == Size(1600, 907));
    // No base: the source stands in.
    CHECK(PostProcessOutputSize(0, 0, 320, 240, DotMatrix) == Size(1280, 960));

    g_name = "whole pixels";
    CHECK(PostOutputSizeWhole(320, 240, 640, 480, CrtPi) == Size(1280, 960));
    CHECK(PostOutputSizeWhole(640, 448, 1280, 896, Lcd3x) == Size(1280, 896));
    CHECK(PostOutputSizeWhole(480, 272, 960, 544, Lcd3x) == Size(1440, 816));
    // The CRTs: 3 pixels a line at least, past the cap (PS2).
    CHECK(PostOutputSizeWhole(640, 448, 1280, 896, CrtGeom) == Size(1920, 1344));
    CHECK(PostOutputSizeWhole(640, 448, 640, 448, ZfastCrt) == Size(1920, 1344));
    CHECK(PostOutputSizeWhole(480, 272, 960, 544, CrtPi) == Size(1440, 816));
    // Custom and Off keep Azahar's size.
    CHECK(PostOutputSizeWhole(480, 272, 960, 544, Custom) == Size(1600, 907));
    CHECK(PostOutputSizeWhole(480, 272, 960, 544, Off) == Size(960, 544));
    // Never below 1x of the console.
    CHECK(PostOutputSizeWhole(1600, 1200, 1600, 1200, CrtPi) == Size(1600, 1200));
}

void Scales() {
    g_name = "native scale";
    CHECK(NativeScale("PS1", 320, 240) == 1);
    CHECK(NativeScale("PS1", 640, 480) == 2);
    CHECK(NativeScale("PS1", 640, 576) == 2); // PAL at 2x
    CHECK(NativeScale("PS1", 1280, 960) == 4);
    CHECK(NativeScale("PS2", 640, 448) == 1);
    CHECK(NativeScale("PS2", 640, 512) == 1); // PAL
    CHECK(NativeScale("PS2", 1280, 896) == 2);
    CHECK(NativeScale("PS2", 640, 224) == 1);
    CHECK(NativeScale("PSP", 480, 272) == 1);
    CHECK(NativeScale("PSP", 960, 544) == 2);
    CHECK(NativeScale("PSP", 1920, 1088) == 4);
    CHECK(NativeScale("", 1280, 960) == 1);
    CHECK(NativeScale("PS1", 640, 0) == 1);
}

void Choices() {
    g_name = "choices";
    using enum PostShaderId;
    CHECK(ShadersFor("PS1") == std::vector<PostShaderId>({Off, CrtGeom, CrtPi, ZfastCrt, Custom}));
    CHECK(ShadersFor("PS2") == ShadersFor("PS1"));
    CHECK(ShadersFor("PSP") == std::vector<PostShaderId>(
                                   {Off, Lcd3x, ZfastLcd, DotMatrix, CrtGeom, CrtPi, ZfastCrt, Custom}));
    CHECK(std::string(ShaderLabel(CrtPi)) == "CRT (crt-pi)");
    CHECK(std::string(ShaderLabel(ZfastLcd)) == "LCD Grid (zfast)");
    CHECK(std::string(ShaderLabel(Custom)) == "Custom (.slang)");
    CHECK(UsesCurvature(CrtGeom) && UsesCurvature(CrtPi) && UsesCurvature(ZfastCrt));
    CHECK(!UsesCurvature(Lcd3x) && !UsesCurvature(DotMatrix) && !UsesCurvature(Off));
    CHECK(BuiltinFilterLinear(CrtPi) && !BuiltinFilterLinear(ZfastLcd));
}

void Presets() {
    g_name = "slangp";
    const SlangPresetSpec arcade = ParseSlangPresetFile(kSlang / "crt-geom-arcade.slangp");
    CHECK(arcade.passes.size() == 1);
    if (!arcade.passes.empty()) {
        CHECK(std::filesystem::path(arcade.passes[0].shader_path) ==
              (kSlang / "crt-geom.slang").lexically_normal());
        CHECK(arcade.passes[0].filter_linear);
    }
    CHECK(arcade.param_overrides.size() == 4);
    CHECK(arcade.param_overrides.count("CURVATURE") && arcade.param_overrides.at("CURVATURE") == 0.22f);
    CHECK(arcade.param_overrides.count("BRIGHT") && arcade.param_overrides.at("BRIGHT") == 1.14f);
    // "parameters" (a list of names) is not a number: not an override.
    CHECK(!arcade.param_overrides.count("parameters"));

    const auto dir = TempDir("slangp");
    std::filesystem::create_directories(dir / "sub");
    Write(dir / "two.slangp", "# a comment\n"
                              "shaders = \"2\"\n"
                              "shader0 = sub/a.slang  # trailing comment\n"
                              "filter_linear0 = false\n"
                              "shader1 = \"../two/b.slang\"\n"
                              "scale_type0 = source\n"
                              "GAMMA = 2.4\n"
                              "NOT_A_NUMBER = abc\n");
    const SlangPresetSpec two = ParseSlangPresetFile(dir / "two.slangp");
    CHECK(two.passes.size() == 2);
    if (two.passes.size() == 2) {
        CHECK(std::filesystem::path(two.passes[0].shader_path) == dir / "sub" / "a.slang");
        CHECK(!two.passes[0].filter_linear);
        CHECK(two.passes[1].filter_linear);
        CHECK(std::filesystem::path(two.passes[1].shader_path) ==
              (dir / ".." / "two" / "b.slang").lexically_normal());
    }
    CHECK(two.param_overrides.size() == 1 && two.param_overrides.count("GAMMA"));
    // A single .slang is one linear pass; anything else nothing.
    CHECK(ParseSlangPresetFile(kSlang / "crt-pi.slang").passes.size() == 1);
    CHECK(ParseSlangPresetFile(dir / "x.glsl").passes.empty());
    CHECK(ParseSlangPresetFile(dir / "missing.slangp").passes.empty());
    // At most 8 passes.
    Write(dir / "many.slangp", "shaders = 20\n" + [] {
        std::string s;
        for (int i = 0; i < 20; i++) {
            s += "shader" + std::to_string(i) + " = p.slang\n";
        }
        return s;
    }());
    CHECK(ParseSlangPresetFile(dir / "many.slangp").passes.size() == 8);
}

void Split() {
    g_name = "split";
    const std::string src = Read(kSlang / "crt-pi.slang");
    CHECK(!src.empty());
    const SlangSplitResult r = SplitSlangSource(src);
    CHECK(r.has_push && r.has_ubo);
    CHECK(r.push_members ==
          std::vector<std::string>({"SourceSize", "OutputSize", "FrameCount", "SCAN_DARK", "MASK_STR"}));
    CHECK(r.ubo_members == std::vector<std::string>({"MVP"}));
    CHECK(r.params.size() == 2);
    if (r.params.size() == 2) {
        CHECK(r.params[0].first == "SCAN_DARK" && r.params[0].second == 0.38f);
        CHECK(r.params[1].first == "MASK_STR" && r.params[1].second == 0.06f);
    }
    CHECK(r.source_binding == 2);
    CHECK(r.vertex_glsl.find("#pragma") == std::string::npos);
    CHECK(r.vertex_glsl.find("gl_Position") != std::string::npos);
    CHECK(r.vertex_glsl.find("FragColor") == std::string::npos);
    CHECK(r.fragment_glsl.find("FragColor") != std::string::npos);
    CHECK(r.fragment_glsl.find("gl_Position") == std::string::npos);
    // Both stages keep the common part (the blocks).
    CHECK(r.fragment_glsl.find("push_constant") != std::string::npos);
    CHECK(r.vertex_glsl.find("push_constant") != std::string::npos);

    const SlangSplitResult o = SplitSlangSource(src, {{"MASK_STR", 0.2f}});
    CHECK(o.params.size() == 2 && o.params[1].second == 0.2f);

    // Original's binding is found too.
    const SlangSplitResult b = SplitSlangSource(
        "#version 450\n#pragma stage fragment\n"
        "layout(set = 0, binding = 5) uniform sampler2D Source;\n"
        "layout(set = 0, binding = 6) uniform sampler2D Original;\n");
    CHECK(b.source_binding == 5 && b.original_binding == 6 && !b.has_push && !b.has_ubo);

    g_name = "pack";
    std::vector<uint8_t> buf;
    std::unordered_map<std::string, float> params{{"SCAN_DARK", 0.38f}, {"MASK_STR", 0.06f}};
    PackSlangMembers(r.push_members, params, {640, 480, 1 / 640.0f, 1 / 480.0f},
                     {640, 480, 1 / 640.0f, 1 / 480.0f}, {1280, 960, 1 / 1280.0f, 1 / 960.0f}, 7,
                     buf);
    // vec4, vec4, uint, float, float = 44 bytes, padded to 48.
    CHECK(buf.size() == 48);
    if (buf.size() == 48) {
        float f[4];
        uint32_t frame = 0;
        std::memcpy(f, buf.data() + 16, 16);
        CHECK(f[0] == 1280 && f[1] == 960);
        std::memcpy(&frame, buf.data() + 32, 4);
        CHECK(frame == 7);
        float dark = 0, mask = 0;
        std::memcpy(&dark, buf.data() + 36, 4);
        std::memcpy(&mask, buf.data() + 40, 4);
        CHECK(dark == 0.38f && mask == 0.06f);
    }
    PackSlangMembers({"MVP", "UNKNOWN"}, params, {}, {}, {}, 0, buf);
    CHECK(buf.size() == 80); // mat4 + float, padded
    if (buf.size() == 80) {
        float m[16];
        std::memcpy(m, buf.data(), 64);
        CHECK(m[0] == 2.0f && m[5] == 2.0f && m[12] == -1.0f && m[15] == 1.0f);
        float unknown = 1;
        std::memcpy(&unknown, buf.data() + 64, 4);
        CHECK(unknown == 0.0f);
    }
}

void Compiles() {
    g_name = "compile";
    using enum PostShaderId;
    const auto vert = CompileGLSL(BuiltinVertSource(), ShaderStage::Vertex);
    CHECK(!vert.empty() && vert[0] == 0x07230203u);
    for (PostShaderId id : {Off, DotMatrix, Lcd3x, ZfastLcd, CrtPi, ZfastCrt, CrtGeom}) {
        std::string err;
        const auto spv = CompileGLSL(BuiltinFragSource(id), ShaderStage::Fragment, &err);
        if (spv.empty()) {
            std::printf("  %s: %s\n", ShaderLabel(id), err.c_str());
        }
        CHECK(!spv.empty() && spv[0] == 0x07230203u); // SPIR-V magic
    }
    // Every shipped .slang, both stages.
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(kSlang)) {
        if (entry.path().extension() != ".slang") {
            continue;
        }
        files++;
        const SlangSplitResult r = SplitSlangSource(Read(entry.path()));
        std::string err;
        const auto v = CompileGLSLWithInclude(r.vertex_glsl, ShaderStage::Vertex,
                                              kSlang.string(), &err);
        const auto f = CompileGLSLWithInclude(r.fragment_glsl, ShaderStage::Fragment,
                                              kSlang.string(), &err);
        if (v.empty() || f.empty()) {
            std::printf("  %s: %s\n", entry.path().filename().string().c_str(), err.c_str());
        }
        CHECK(!v.empty() && !f.empty());
    }
    CHECK(files == 5);

    g_name = "include";
    const auto dir = TempDir("include");
    std::filesystem::create_directories(dir / "lib");
    Write(dir / "lib" / "common.inc", "#include \"more.inc\"\nvec3 Tint(vec3 c) { return c * K; }\n");
    Write(dir / "lib" / "more.inc", "const float K = 0.5;\n");
    const std::string frag = "#version 450\n#extension GL_GOOGLE_include_directive : require\n"
                             "#include \"lib/common.inc\"\n"
                             "layout(location = 0) out vec4 o;\n"
                             "void main() { o = vec4(Tint(vec3(1.0)), 1.0); }\n";
    std::string err;
    CHECK(!CompileGLSLWithInclude(frag, ShaderStage::Fragment, dir.string(), &err).empty());
    // A file that isn't there fails, with the compiler's message.
    std::string missing_err;
    CHECK(CompileGLSLWithInclude("#version 450\n#extension GL_GOOGLE_include_directive : require\n"
                                 "#include \"nope.inc\"\nvoid main() {}\n",
                                 ShaderStage::Fragment, dir.string(), &missing_err)
              .empty());
    CHECK(!missing_err.empty());
    // CompileGLSL refuses includes.
    CHECK(CompileGLSL(frag, ShaderStage::Fragment).empty());
}

void Files() {
    g_name = "files";
    const auto mine = TempDir("files-mine");
    const auto shipped = TempDir("files-shipped");
    Write(mine / "b.slangp", "shaders = 1\nshader0 = b.slang\n");
    Write(mine / "A.SLANG", "x");
    Write(mine / "notes.txt", "x");
    Write(shipped / "b.slangp", "other");
    Write(shipped / "c.slang", "x");
    SetShaderFolders({mine, shipped});
    const std::vector<std::string> files = CustomShaderFiles();
    CHECK(files == std::vector<std::string>({"A.SLANG", "b.slangp", "c.slang"}));
    CHECK(ResolveCustomShader("b.slangp") == mine / "b.slangp"); // the player's folder first
    CHECK(ResolveCustomShader("c.slang") == shipped / "c.slang");
    CHECK(ResolveCustomShader("../files-mine/b.slangp").empty());
    CHECK(ResolveCustomShader("").empty());
    CHECK(ResolveCustomShader("gone.slang").empty());
    CHECK(CustomShaderNumber("c.slang") == 3);
    CHECK(CustomShaderNumber("gone.slang") == 0);
    CHECK(CustomShaderNumber("") == 0);
    CHECK(CustomShaderName(1) == "A.SLANG");
    CHECK(CustomShaderName(0).empty() && CustomShaderName(4).empty());
}

void MenuRows() {
    g_name = "menu";
    using namespace PSXR::VR::UI;
    MemorySettingsStore store;
    SetDefaults(store);
    SettingState state;
    state.values = ReadSettings(store, "");
    state.console = Console::PS1;
    const auto shown = [&](SettingId id) {
        for (const SettingRow* row : GetRows(MenuSection::Display, state)) {
            if (row->id == id) {
                return true;
            }
        }
        return false;
    };
    // Off by default: only the Shader row.
    CHECK(state.Get(SettingId::Shader) == 0.0);
    CHECK(shown(SettingId::Shader));
    CHECK(!shown(SettingId::ShaderStrength) && !shown(SettingId::CrtCurvature) &&
          !shown(SettingId::CustomShader));
    CHECK(GetSettingRow(SettingId::Shader).scope == Scope::PerGame);
    // The console's choices.
    std::vector<SettingOption> options = GetOptions(GetSettingRow(SettingId::Shader), state);
    CHECK(options.size() == 5 && options[1].label == "CRT Geom");
    state.console = Console::PSP;
    options = GetOptions(GetSettingRow(SettingId::Shader), state);
    CHECK(options.size() == 8 && options[1].label == "LCD (lcd3x)");
    // A CRT: Strength and Curvature.
    state.Set(SettingId::Shader, static_cast<double>(PostShaderId::CrtPi));
    CHECK(shown(SettingId::ShaderStrength) && shown(SettingId::CrtCurvature));
    // An LCD: Strength only.
    state.Set(SettingId::Shader, static_cast<double>(PostShaderId::Lcd3x));
    CHECK(shown(SettingId::ShaderStrength) && !shown(SettingId::CrtCurvature));
    // Custom: the file only.
    state.Set(SettingId::Shader, static_cast<double>(PostShaderId::Custom));
    CHECK(shown(SettingId::CustomShader) && !shown(SettingId::ShaderStrength));
    // Strength 0..100 in steps of 5, shown in percent.
    const SettingRow& strength = GetSettingRow(SettingId::ShaderStrength);
    CHECK(FormatValue(strength, 100.0) == "100%");
    CHECK(SliderValue(strength, 0.52f) == 50.0);
    // Locked in Immersive, with why.
    CHECK(GetLock(GetSettingRow(SettingId::Shader), state) == Lock::None);
    state.Set(SettingId::ImmersiveMode, 1.0); // host3d's Immersive Mode
    CHECK(GetLock(GetSettingRow(SettingId::Shader), state) == Lock::NoScreen);
    CHECK(GetLock(GetSettingRow(SettingId::CustomShader), state) == Lock::NoScreen);
    CHECK(!ExplainLock(Lock::NoScreen).empty());

    g_name = "custom shader store";
    // The files of Files(): A.SLANG, b.slangp, c.slang.
    const SettingRow& custom = GetSettingRow(SettingId::CustomShader);
    options = GetOptions(custom, state);
    CHECK(options.size() == 4 && options[0].label == "None" && options[3].label == "c.slang");
    WriteSetting(store, SettingId::CustomShader, 3, Scope::Global, "");
    CHECK(store.GetString(Keys::kCustomShader, "") == "c.slang");
    WriteSetting(store, SettingId::CustomShader, 2, Scope::PerGame, "SCUS-94900");
    CHECK(store.GetString(PerGameKey(Keys::kCustomShader, "SCUS-94900"), "") == "b.slangp");
    SettingValues v = ReadSettings(store, "SCUS-94900");
    const auto i = static_cast<std::size_t>(SettingId::CustomShader);
    CHECK(v.global[i] == 3 && v.game[i] == 2 && v.own.test(i));
    CHECK(FormatValue(custom, 2) == "b.slangp" && FormatValue(custom, 0) == "None");
    v = ReadSettings(store, "OTHER-00000");
    CHECK(v.game[i] == 3 && !v.own.test(i));
    UseGlobalValues(store, MenuSection::Display, "SCUS-94900");
    CHECK(ReadSettings(store, "SCUS-94900").game[i] == 3);
    // Shader and Strength are stored as numbers under their keys.
    WriteSetting(store, SettingId::Shader, static_cast<double>(PostShaderId::CrtGeom), Scope::Global, "");
    CHECK(store.GetInt(Keys::kShader, -1) == 8);
}

} // namespace

int main() {
    OutputSizes();
    Scales();
    Choices();
    Presets();
    Split();
    Compiles();
    Files();
    MenuRows();
    std::printf("post_shaders_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
