# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Flat: a core's frame in a desktop window, through the headset's passes (flat_presenter.h).
# pcsx2-qt's PS1/PSP slot uses it; the native PS2 can.
add_library(psxr_vr_flat STATIC flat_presenter.cpp flat_presenter.h)
target_link_libraries(psxr_vr_flat PUBLIC psxr_vr PRIVATE psxr_vr_png)
if(NOT MSVC)
	target_compile_options(psxr_vr_flat PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()
add_executable(flat_layout_test tests/flat_layout_test.cpp)
target_link_libraries(flat_layout_test PRIVATE psxr_vr_flat)
add_test(NAME flat_layout COMMAND flat_layout_test)
if(NOT PSXR_VR_STANDALONE) # pcsx2-qt's window (common/WindowInfo.h)
	add_executable(flat_window_test tests/flat_window_test.cpp)
	target_include_directories(flat_window_test PRIVATE ${CMAKE_SOURCE_DIR})
	target_link_libraries(flat_window_test PRIVATE psxr_vr_flat)
	add_test(NAME flat_window COMMAND flat_window_test)
endif()
