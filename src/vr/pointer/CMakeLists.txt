# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Pointing at the menu (Azahar VR's src/frame_xr/input geometry and vis/beam): poses, the ray
# from a controller's aim, where it hits a panel, the beam quads and when a hand counts as idle,
# and the grip that moves the menu (panel_grab.h). No OpenXR or Vulkan.
# The geometry and the input frame are Azahar VR's shared ones (src/vr_shared/frame_xr/input).
add_library(psxr_vr_pointer STATIC beam.cpp beam.h panel_grab.cpp panel_grab.h)
target_link_libraries(psxr_vr_pointer PUBLIC vr_shared_menu)
target_include_directories(psxr_vr_pointer PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_pointer PUBLIC cxx_std_20)

add_executable(pointer_test tests/pointer_test.cpp)
target_link_libraries(pointer_test PRIVATE psxr_vr_pointer)
add_test(NAME pointer COMMAND pointer_test)
