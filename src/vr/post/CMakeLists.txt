# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR shaders: Azahar VR's post-process pass on the shared VR host (post_process.h).
# - psxr_vr_post_cpu: the curated shaders' GLSL, the .slang / .slangp parsing, the output size
#   rule, the Custom Shader file list. No Vulkan, no glslang: the menu and the tests use it.
# - The Vulkan pass and the glslang compiler go into psxr_vr itself (the session runs them).
#   glslang is the system's (desktop) or the Frame sysroot's (libglslang.so.16, which SteamOS
#   ships and DuckStation's libshaderc_shared already loads).
# - slang/: the shader files that ship next to psxr-vrhost (Custom Shader's starter set).

add_library(psxr_vr_post_cpu STATIC post_shaders.cpp post_shaders.h shader_files.cpp shader_files.h
	super_res.cpp super_res.h) # PSXR super resolution: super_res.*
target_include_directories(psxr_vr_post_cpu PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_post_cpu PUBLIC cxx_std_20)
if(NOT MSVC)
	target_compile_options(psxr_vr_post_cpu PRIVATE -Wall -Wextra)
endif()

find_path(PSXR_GLSLANG_INCLUDE glslang/Public/ShaderLang.h)
find_library(PSXR_GLSLANG_LIB glslang)
find_library(PSXR_GLSLANG_LIMITS_LIB glslang-default-resource-limits)
if(NOT PSXR_GLSLANG_INCLUDE OR NOT PSXR_GLSLANG_LIB OR NOT PSXR_GLSLANG_LIMITS_LIB)
	message(FATAL_ERROR "PSXR shaders: glslang not found (headers ${PSXR_GLSLANG_INCLUDE}, "
		"library ${PSXR_GLSLANG_LIB}, limits ${PSXR_GLSLANG_LIMITS_LIB})")
endif()
target_sources(psxr_vr PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/glsl_compile.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/post_process.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/super_res_pass.cpp" # PSXR super resolution
	"${CMAKE_CURRENT_SOURCE_DIR}/session_super_res.cpp")
target_include_directories(psxr_vr PRIVATE "${PSXR_GLSLANG_INCLUDE}")
target_link_libraries(psxr_vr PUBLIC psxr_vr_post_cpu ${PSXR_GLSLANG_LIB} ${PSXR_GLSLANG_LIMITS_LIB})
# PSXR android: glslang is static there (shaderc's copy, notes/ANDROID.md): its SPIR-V half and
# SPIRV-Tools come with it.
if(ANDROID)
	find_library(PSXR_GLSLANG_SPIRV_LIB SPIRV REQUIRED)
	find_library(PSXR_SPIRV_TOOLS_OPT_LIB SPIRV-Tools-opt REQUIRED)
	find_library(PSXR_SPIRV_TOOLS_LIB SPIRV-Tools REQUIRED)
	target_link_libraries(psxr_vr PUBLIC ${PSXR_GLSLANG_SPIRV_LIB} ${PSXR_SPIRV_TOOLS_OPT_LIB}
		${PSXR_SPIRV_TOOLS_LIB})
endif()

# The shader files next to the host (bin/shaders), as a release ships them.
file(GLOB PSXR_SLANG_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/slang/*.slang*" "${CMAKE_CURRENT_SOURCE_DIR}/slang/LICENSES.txt")
file(COPY ${PSXR_SLANG_FILES} DESTINATION "${CMAKE_BINARY_DIR}/host/shaders")

enable_testing()
add_executable(post_shaders_test tests/post_shaders_test.cpp)
target_link_libraries(post_shaders_test PRIVATE psxr_vr psxr_vr_menu)
target_include_directories(post_shaders_test PRIVATE "${PSXR_GLSLANG_INCLUDE}")
target_compile_definitions(post_shaders_test PRIVATE
	PSXR_SLANG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/slang")
add_test(NAME post_shaders COMMAND post_shaders_test)

# PSXR super resolution: Azahar's Super Resolution tests.
add_executable(super_res_test tests/super_res_test.cpp)
target_link_libraries(super_res_test PRIVATE psxr_vr psxr_vr_menu)
add_test(NAME super_res COMMAND super_res_test)
