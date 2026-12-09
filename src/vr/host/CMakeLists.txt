# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# psxr-vrhost: loads one libretro core on the OpenXR runtime's Vulkan device and shows its picture
# on a screen in the headset (or the mock runtime, src/vr/tools/xrmock). The frontend itself is
# psxr_libretro (src/vr/libretro); this is the command line and the test checks.
# PSXR android: on Android the same code is libpsxr.so, started by the APK's activity
# (src/vr/android).
if(ANDROID)
	add_library(psxr SHARED main.cpp host_run.cpp ../android/android_main.cpp)
	target_include_directories(psxr PRIVATE "${PSXR_ROOT}/3rdparty/libretro")
	target_link_libraries(psxr PRIVATE psxr_libretro psxr_vr_shell psxr_vr_stereo psxr_vr ZLIB::ZLIB
		Threads::Threads ${CMAKE_DL_LIBS} log android)
	target_link_options(psxr PRIVATE "-Wl,--no-undefined")
	return()
endif()
add_executable(psxr-vrhost main.cpp host_run.cpp)
target_link_libraries(psxr-vrhost PRIVATE psxr_libretro psxr_vr_shell psxr_vr_stereo psxr_vr ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS})
