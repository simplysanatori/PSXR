# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The Controls tab's half that needs the bindings (controls_page.h): Global or Per-Game controls,
# Edit Controls' chips and listening, the pad drawn with its lines. No OpenXR.
add_library(psxr_vr_controls STATIC controls_page.cpp controls_page.h)
target_link_libraries(psxr_vr_controls PUBLIC psxr_vr_menu psxr_vr_input psxr_vr_padart vr_shared_menu)
if(NOT MSVC)
	target_compile_options(psxr_vr_controls PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

add_executable(controls_page_test tests/controls_page_test.cpp)
target_link_libraries(controls_page_test PRIVATE psxr_vr_controls)
add_test(NAME controls_page COMMAND controls_page_test)
