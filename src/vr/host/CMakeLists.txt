# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# psxr-vrhost: loads one libretro core on the OpenXR runtime's Vulkan device and shows its picture
# on a screen in the headset (or the mock runtime, src/vr/tools/xrmock). The frontend itself is
# psxr_libretro (src/vr/libretro); this is the command line and the test checks.
# A game's wiring on the frontend (its key, 3D, Diorama, the shell): psxr-vrhost's runs and
# pcsx2-qt's PS1/PSP slot (pcsx2-qt/PSXR/PsxrCoreHost) alike.
add_library(psxr_vr_coregame STATIC core_game.cpp core_game.h)
target_include_directories(psxr_vr_coregame PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(psxr_vr_coregame PUBLIC psxr_libretro psxr_vr_shell psxr_vr_stereo psxr_vr psxr_vr_mods psxr_vr_covers psxr_vr_achievements)
# PSXR achievements: PSXR/<version> for RetroAchievements, as pcsx2-qt's (BuildVersion::GitRev).
execute_process(COMMAND git describe --tags --always WORKING_DIRECTORY "${PSXR_ROOT}"
	OUTPUT_VARIABLE PSXR_HOST_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT PSXR_HOST_VERSION)
	set(PSXR_HOST_VERSION "0")
endif()
set_source_files_properties(main.cpp PROPERTIES COMPILE_DEFINITIONS "PSXR_HOST_VERSION=\"${PSXR_HOST_VERSION}\"")
# PSXR android: on Android the same code is libpsxr.so, started by the APK's activity
# (src/vr/android).
if(ANDROID)
	add_library(psxr SHARED main.cpp host_run.cpp ../android/android_main.cpp)
	target_include_directories(psxr PRIVATE "${PSXR_ROOT}/3rdparty/libretro")
	target_link_libraries(psxr PRIVATE psxr_vr_coregame psxr_libretro psxr_vr_shell psxr_vr_stereo psxr_vr
		ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS} log android)
	target_link_options(psxr PRIVATE "-Wl,--no-undefined")
	return()
endif()
add_executable(psxr-vrhost main.cpp host_run.cpp)
target_link_libraries(psxr-vrhost PRIVATE psxr_vr_coregame psxr_libretro psxr_vr_shell psxr_vr_stereo psxr_vr ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS})
