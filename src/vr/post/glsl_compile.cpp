// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.
//
// PSXR: Azahar VR's vk_shader_util.cpp (fix/super-res-stabilise db2951904) CompileGLSL and
// CompileGLSLWithInclude. glslang's own default limits (GetDefaultResources) stand in for
// Azahar's DefaultTBuiltInResource table, and the optimizer is always on.

#include "vr/post/glsl_compile.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/SPIRV/GlslangToSpv.h>

#include "vr/log.h"

namespace PSXR::VR::Post {
namespace {

EShLanguage ToEshShaderStage(ShaderStage stage) {
    return stage == ShaderStage::Vertex ? EShLangVertex : EShLangFragment;
}

bool InitializeCompiler() {
    static std::once_flag init_flag;
    static bool glslang_initialized = false;

    std::call_once(init_flag, []() {
        if (!glslang::InitializeProcess()) {
            VR_LOG_ERROR("post: failed to initialize the glslang shader compiler");
            return;
        }
        std::atexit([]() { glslang::FinalizeProcess(); });
        glslang_initialized = true;
    });

    return glslang_initialized;
}

std::filesystem::path Utf8ToPath(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string PathToUtf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

class LocalIncluder final : public glslang::TShader::Includer {
public:
    explicit LocalIncluder(std::filesystem::path root_) : root{std::move(root_)} {}

    IncludeResult* includeLocal(const char* header_name, const char* includer_name,
                                size_t /*depth*/) override {
        std::filesystem::path base = root;
        if (includer_name && includer_name[0] != '\0') {
            std::filesystem::path inc_p = Utf8ToPath(includer_name);
            if (inc_p.has_parent_path()) {
                base = inc_p.parent_path();
            }
        }
        const std::filesystem::path resolved = (base / Utf8ToPath(header_name)).lexically_normal();
        std::ifstream f(resolved, std::ios::binary);
        if (!f) {
            return nullptr;
        }
        std::ostringstream ss;
        ss << f.rdbuf();
        auto* content = new std::string(ss.str());
        return new IncludeResult(PathToUtf8(resolved), content->data(), content->size(), content);
    }

    IncludeResult* includeSystem(const char* header_name, const char* includer_name,
                                 size_t depth) override {
        return includeLocal(header_name, includer_name, depth);
    }

    void releaseInclude(IncludeResult* result) override {
        if (result) {
            delete static_cast<std::string*>(result->userData);
            delete result;
        }
    }

private:
    std::filesystem::path root;
};

std::vector<uint32_t> Compile(std::string_view code, ShaderStage stage,
                              glslang::TShader::Includer& includer, std::string* error_out) {
    if (!InitializeCompiler()) {
        if (error_out) {
            *error_out = "glslang compiler init failed";
        }
        return {};
    }
    const EProfile profile = ECoreProfile;
    const EShMessages messages =
        static_cast<EShMessages>(EShMsgDefault | EShMsgSpvRules | EShMsgVulkanRules);
    const EShLanguage lang = ToEshShaderStage(stage);

    const char* src_ptr = code.data();
    const int src_len = static_cast<int>(code.size());

    auto shader = std::make_unique<glslang::TShader>(lang);
    shader->setEnvTarget(glslang::EShTargetSpv,
                         glslang::EShTargetLanguageVersion::EShTargetSpv_1_3);
    shader->setStringsWithLengths(&src_ptr, &src_len, 1);

    if (!shader->parse(GetDefaultResources(), 450, profile, false, true, messages, includer)) {
        const std::string log = shader->getInfoLog();
        VR_LOG_WARNING("post: shader parse error:\n%s", log.c_str());
        if (error_out) {
            *error_out = log;
        }
        return {};
    }

    auto program = std::make_unique<glslang::TProgram>();
    program->addShader(shader.get());
    if (!program->link(messages)) {
        const std::string log = program->getInfoLog();
        VR_LOG_WARNING("post: shader link error:\n%s", log.c_str());
        if (error_out) {
            *error_out = log;
        }
        return {};
    }

    glslang::TIntermediate* intermediate = program->getIntermediate(lang);
    std::vector<uint32_t> out_code;
    spv::SpvBuildLogger logger;
    glslang::SpvOptions options;
    options.disableOptimizer = false;
    options.validate = false;
    options.optimizeSize = true;
    out_code.reserve(8 * 1024);
    glslang::GlslangToSpv(*intermediate, out_code, &logger, &options);
    return out_code;
}

} // namespace

std::vector<uint32_t> CompileGLSL(std::string_view code, ShaderStage stage,
                                  std::string* error_out) {
    glslang::TShader::ForbidIncluder includer;
    return Compile(code, stage, includer, error_out);
}

std::vector<uint32_t> CompileGLSLWithInclude(std::string_view code, ShaderStage stage,
                                             std::string_view include_dir,
                                             std::string* error_out) {
    LocalIncluder includer{Utf8ToPath(include_dir)};
    return Compile(code, stage, includer, error_out);
}

} // namespace PSXR::VR::Post
