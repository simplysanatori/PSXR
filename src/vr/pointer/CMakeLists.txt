# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Pointing at the menu (Azahar VR's src/frame_xr/input geometry and vis/beam): poses, the ray
# from a controller's aim, where it hits a panel, the beam quads and when a hand counts as idle,
# and the grip that moves the menu (panel_grab.h). No OpenXR or Vulkan.
add_library(psxr_vr_pointer STATIC beam.cpp beam.h geometry.cpp geometry.h input_frame.h
	panel_grab.cpp panel_grab.h types.h)
target_include_directories(psxr_vr_pointer PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_pointer PUBLIC cxx_std_20)

add_executable(pointer_test tests/pointer_test.cpp)
target_link_libraries(pointer_test PRIVATE psxr_vr_pointer)
add_test(NAME pointer COMMAND pointer_test)
