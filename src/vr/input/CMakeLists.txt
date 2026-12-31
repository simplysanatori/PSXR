# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The input layer between the headset's controllers (OpenXR actions, read elsewhere) and the
# libretro joypad: PadFilter, the bindings it reads (bindings.h) and their unit tests. No OpenXR,
# no clock.
add_library(psxr_vr_input STATIC bindings.cpp bindings.h chord_latch.h controls_edit.cpp controls_edit.h
	gamepad_store.cpp gamepad_store.h gamepads.cpp gamepads.h pad_filter.cpp pad_filter.h)
target_link_libraries(psxr_vr_input PUBLIC psxr_vr_settings)
target_include_directories(psxr_vr_input PUBLIC "${PSXR_ROOT}/src" "${PSXR_ROOT}/3rdparty/libretro")
target_compile_features(psxr_vr_input PUBLIC cxx_std_20)
if(NOT MSVC)
	target_compile_options(psxr_vr_input PRIVATE -Wall -Wextra)
endif()

enable_testing()
add_executable(pad_filter_test tests/pad_filter_test.cpp)
target_link_libraries(pad_filter_test PRIVATE psxr_vr_input)
add_test(NAME pad_filter COMMAND pad_filter_test)

add_executable(bindings_test tests/bindings_test.cpp)
target_link_libraries(bindings_test PRIVATE psxr_vr_input)
add_test(NAME bindings COMMAND bindings_test)

add_executable(gamepads_test tests/gamepads_test.cpp)
target_link_libraries(gamepads_test PRIVATE psxr_vr_input)
add_test(NAME gamepads COMMAND gamepads_test)

add_executable(gamepad_store_test tests/gamepad_store_test.cpp)
target_link_libraries(gamepad_store_test PRIVATE psxr_vr_input)
add_test(NAME gamepad_store COMMAND gamepad_store_test)
