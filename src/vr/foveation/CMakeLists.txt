# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR foveation: Azahar VR's rings (foveation_rings.h) and the shared answer the cores get
# (foveation_state.*). The menu rows are built into psxr_vr_menu, the XR side into psxr_vr.
add_library(psxr_vr_foveation STATIC foveation_state.cpp foveation_state.h foveation_rings.h
	foveation_settings.cpp foveation_settings.h)
target_link_libraries(psxr_vr_foveation PUBLIC psxr_vr_settings)
target_include_directories(psxr_vr_foveation PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_foveation PUBLIC cxx_std_20)
if(NOT MSVC)
	target_compile_options(psxr_vr_foveation PRIVATE -Wall -Wextra)
endif()

enable_testing()
add_executable(foveation_test tests/foveation_test.cpp)
target_link_libraries(foveation_test PRIVATE psxr_vr_foveation psxr_vr_menu)
add_test(NAME foveation COMMAND foveation_test)
