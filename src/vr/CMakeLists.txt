# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR's VR module: psxr_vr (static library, no PCSX2 or libretro headers in its core files) and
# psxr-vrhost (src/vr/host). Comes in from the top-level CMakeLists.txt with -DPSXR_VR=ON, or
# builds on its own: cmake -S src/vr -B <build> [-DCMAKE_TOOLCHAIN_FILE=...].
cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
	project(psxr_vr C CXX)
	set(CMAKE_CXX_STANDARD 20)
	set(CMAKE_CXX_STANDARD_REQUIRED ON)
	set(PSXR_VR_STANDALONE ON)
endif()
get_filename_component(PSXR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
# PSXR desktop: in the PCSX2 tree (pcsx2-qt links the VR module) PCSX2's -fno-exceptions applies
# here too; the shader preset reader catches its own (vr/post), so this directory turns them on.
if(NOT PSXR_VR_STANDALONE AND NOT MSVC)
	add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-fexceptions>")
endif()
if(NOT PSXR_VR_STANDALONE AND MSVC)
	# The same on Windows, where PCSX2 also takes the standard library's own exceptions out.
	get_directory_property(PSXR_DEFINITIONS COMPILE_DEFINITIONS)
	list(REMOVE_ITEM PSXR_DEFINITIONS "_HAS_EXCEPTIONS=0")
	set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "${PSXR_DEFINITIONS}")
	add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/EHsc>")
endif()

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)

# Vulkan, OpenXR and libretro headers from the tree's 3rdparty (no loaders are linked: both are
# opened at run time).
add_library(psxr_vr_headers INTERFACE)
target_include_directories(psxr_vr_headers INTERFACE
	"${PSXR_ROOT}/3rdparty/vulkan/include"
	"${PSXR_ROOT}/3rdparty/openxr/include"
	"${PSXR_ROOT}/src")
# PSXR next: Azahar VR's shared VR menu files (frame_xr/input/input_frame.h and the rest) and
# PSXR's own versions of the headers they read from Azahar's common/ (shared_menu/host).
target_include_directories(psxr_vr_headers INTERFACE
	"${CMAKE_CURRENT_SOURCE_DIR}/shared_menu/host"
	"${PSXR_ROOT}/src/vr_shared")

# The settings store on its own: the menu and the Qt pages use it without the XR side.
add_library(psxr_vr_settings STATIC settings_store.cpp)
target_include_directories(psxr_vr_settings PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_settings PUBLIC cxx_std_20)

# The log on its own (PSXR frame gen: the DLL reader logs without the XR side).
add_library(psxr_vr_log STATIC log.cpp)
target_include_directories(psxr_vr_log PUBLIC "${PSXR_ROOT}/src")

# The module: OpenXR session, the screen pass, pacing, the settings store. Platform split in
# platform.h (Linux x86_64 and aarch64; Windows meant to compile).
# Where Immersive's window stands: the session's, the shell's and the menu's.
add_library(psxr_vr_immersive_window STATIC stereo/immersive_window.cpp)
target_link_libraries(psxr_vr_immersive_window PUBLIC psxr_vr_headers psxr_vr_settings vr_shared_menu)

add_library(psxr_vr STATIC
	overlay_images.cpp
	pacing.cpp
	frame_passes.cpp
	screen_present.cpp
	session.cpp
	dynamic_res.cpp
	dynamic_res_timer.cpp
	stereo/depth_shift_pass.cpp
	stereo/eye_convergence.cpp
	stereo/gaze_probe.cpp
	vulkan_bridge.cpp
	xr_actions.cpp
	xr_loader.cpp
	# PSXR diorama: 2D games' layers (Azahar VR's Diorama)
	"${PSXR_ROOT}/src/vr_shared/common/dynamic_depth_router.cpp"
	diorama/diorama_host.cpp
	diorama/diorama_renderer.cpp
	diorama/diorama_settings.cpp
	diorama/diorama_vk.cpp
	diorama/layer_intake.cpp
	diorama/layer_shader.cpp
	# PSXR foveation: the eye gaze action and each frame's answer for the cores
	foveation/foveation_xr.cpp
	# PSXR next-scale: World Scale eased for the cores (PSXR_GET_WORLD_SCALE)
	stereo/world_scale.cpp
	# the size of Immersive's picture (PSXR_GET_LENS_SCALE)
	stereo/lens_scale.cpp)
target_link_libraries(psxr_vr PUBLIC psxr_vr_headers psxr_vr_settings psxr_vr_log Threads::Threads ${CMAKE_DL_LIBS})
# PSXR next-rows: Dynamic Resolution's controller is Azahar's (vr_shared, in the shared menu's library).
target_link_libraries(psxr_vr PUBLIC vr_shared_menu psxr_vr_immersive_window)
target_link_libraries(psxr_vr PUBLIC psxr_vr_foveation) # PSXR foveation
if(NOT MSVC)
	target_compile_options(psxr_vr PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

enable_testing()

# PSXR imm-polish: how far ahead the core's eyes are located (pose_lead.h).
add_executable(pose_lead_test tests/pose_lead_test.cpp)
target_link_libraries(pose_lead_test PRIVATE psxr_vr_headers)
add_test(NAME pose_lead COMMAND pose_lead_test)

# PSXR: Dynamic Resolution over the Steam Frame's own seconds, with its rules and with PC VR's.
if(NOT WIN32)
	add_executable(dynamic_res_test tests/dynamic_res_test.cpp)
	target_link_libraries(dynamic_res_test PRIVATE psxr_vr)
	add_test(NAME dynamic_res COMMAND dynamic_res_test)
	add_test(NAME dynamic_res_pc COMMAND dynamic_res_test pc)
endif()

# PSXR: which GitHub release is newer than this build (release_check.h).
add_executable(release_check_test tests/release_check_test.cpp)
target_link_libraries(release_check_test PRIVATE psxr_vr_headers)
add_test(NAME release_check COMMAND release_check_test)

# PSXR android: the settings kept in an INI file.
add_executable(settings_ini_test tests/settings_ini_test.cpp)
target_link_libraries(settings_ini_test PRIVATE psxr_vr_settings)
add_test(NAME settings_ini COMMAND settings_ini_test)

# PSXR: numbers in every locale (program_locale.h), the PS1 BIOS files of a folder (pcsx2/ps1_bios.h)
add_executable(program_locale_test tests/program_locale_test.cpp)
target_include_directories(program_locale_test PRIVATE "${PSXR_ROOT}/src")
target_compile_features(program_locale_test PRIVATE cxx_std_20)
add_test(NAME program_locale COMMAND program_locale_test)
add_executable(ps1_bios_test tests/ps1_bios_test.cpp)
target_include_directories(ps1_bios_test PRIVATE "${PSXR_ROOT}/src")
target_compile_features(ps1_bios_test PRIVATE cxx_std_20)
add_test(NAME ps1_bios COMMAND ps1_bios_test)

# PSXR foveation: the rings, the gaze in each eye's picture, the cores' answer (no XR or Vulkan).
add_subdirectory(foveation)

# PSXR shaders: the post-process pass (in psxr_vr) and its CPU half (the menu's Shader rows).
add_subdirectory(post)
# PSXR frame gen: Lossless Scaling Frame Generation from the player's own Lossless.dll.
add_subdirectory(framegen)

# The VR menu (no XR or Vulkan): Azahar VR's, shared (src/vr_shared), and PSXR's side of it.
add_subdirectory(shared_menu)
add_subdirectory(ui)
add_subdirectory(menu)

# The controller drawings (PadArt), the input layer between OpenXR actions and the cores, the
# Controls tab's bindings half (controls), the Qt pages and the 3D on the screen (stereo).
foreach(dir audio padart input controls qt pointer qt_mirror stereo vis shell libretro diorama pcsx2 flat mods online covers achievements)
	if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/CMakeLists.txt")
		add_subdirectory(${dir})
	endif()
endforeach()

add_subdirectory(host)
