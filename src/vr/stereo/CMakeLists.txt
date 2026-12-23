# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR vr-stereo: Geometry 3D on the Stereo Screen (the setting, the core option, the toggle) and
# its unit test. No OpenXR, no libretro.
add_library(psxr_vr_stereo STATIC stereo_screen.cpp stereo_screen.h)
target_link_libraries(psxr_vr_stereo PUBLIC psxr_vr psxr_vr_menu psxr_vr_settings)
if(NOT MSVC)
	target_compile_options(psxr_vr_stereo PRIVATE -Wall -Wextra)
endif()

enable_testing()
add_executable(stereo_screen_test tests/stereo_screen_test.cpp)
target_link_libraries(stereo_screen_test PRIVATE psxr_vr_stereo)
add_test(NAME stereo_screen COMMAND stereo_screen_test)

# PSXR host3d: Z-Buffer 3D's maths and the passes' numbers.
add_executable(depth_shift_test tests/depth_shift_test.cpp)
target_link_libraries(depth_shift_test PRIVATE psxr_vr)
add_test(NAME depth_shift COMMAND depth_shift_test)

# Eye-Tracked Convergence: the ease, the match, the follower.
add_executable(eye_convergence_test tests/eye_convergence_test.cpp)
target_link_libraries(eye_convergence_test PRIVATE psxr_vr)
add_test(NAME eye_convergence COMMAND eye_convergence_test)
