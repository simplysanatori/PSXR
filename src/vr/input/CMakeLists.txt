# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The input layer between the headset's controllers (OpenXR actions, read elsewhere) and the
# libretro joypad: PadFilter and its unit tests. No OpenXR, no clock.
add_library(psxr_vr_input STATIC chord_latch.h pad_filter.cpp pad_filter.h)
target_include_directories(psxr_vr_input PUBLIC "${PSXR_ROOT}/src" "${PSXR_ROOT}/3rdparty/libretro")
target_compile_features(psxr_vr_input PUBLIC cxx_std_20)
if(NOT MSVC)
	target_compile_options(psxr_vr_input PRIVATE -Wall -Wextra)
endif()

enable_testing()
add_executable(pad_filter_test tests/pad_filter_test.cpp)
target_link_libraries(pad_filter_test PRIVATE psxr_vr_input)
add_test(NAME pad_filter COMMAND pad_filter_test)
