# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The controller pictures of the VR menu's Controls tab (Boto VR's PadArt interface; placeholder
# drawing until the real ones land) and padart_dump, which writes them to PNG.
add_library(psxr_vr_padart STATIC pad_art.cpp pad_art.h)
target_link_libraries(psxr_vr_padart PUBLIC psxr_vr_menu)
if(NOT MSVC)
	target_compile_options(psxr_vr_padart PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

add_executable(padart_dump padart_dump.cpp)
target_link_libraries(padart_dump PRIVATE psxr_vr_padart ZLIB::ZLIB)

enable_testing()
add_executable(padart_test padart_test.cpp)
target_link_libraries(padart_test PRIVATE psxr_vr_padart)
add_test(NAME padart_labels COMMAND padart_test)
