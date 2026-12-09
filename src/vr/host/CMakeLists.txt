# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# psxr-vrhost: loads one libretro core on the OpenXR runtime's Vulkan device and shows its picture
# on a screen in the headset (or the mock runtime, src/vr/tools/xrmock).
add_executable(psxr-vrhost libretro_test_host.cpp)
target_include_directories(psxr-vrhost PRIVATE
	"${PSXR_ROOT}/3rdparty/libretro"
	"${CMAKE_CURRENT_SOURCE_DIR}/../libretro")
target_link_libraries(psxr-vrhost PRIVATE psxr_vr_headers ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS})
