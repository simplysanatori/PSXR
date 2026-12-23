# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR diorama: the Diorama's tests and its synthetic test core. The code itself is in psxr_vr
# (src/vr/CMakeLists.txt).
enable_testing()

# Azahar's diorama_renderer_tests.cpp (ported), the settings and the menu rows.
add_executable(diorama_test tests/diorama_test.cpp)
target_link_libraries(diorama_test PRIVATE psxr_vr psxr_vr_menu)
add_test(NAME diorama COMMAND diorama_test)

# Which of LayerIntake's sets the core writes and the headset shows, on a simulated GPU.
add_executable(slot_ring_test tests/slot_ring_test.cpp)
target_link_libraries(slot_ring_test PRIVATE psxr_vr)
add_test(NAME slot_ring COMMAND slot_ring_test)

# The pass's resolution and the part of the eye images drawn.
add_executable(pass_scale_test tests/pass_scale_test.cpp)
target_link_libraries(pass_scale_test PRIVATE psxr_vr)
add_test(NAME pass_scale COMMAND pass_scale_test)

# LayerIntake's GPU pass against Azahar's CPU FillHidden (needs a Vulkan device; skipped without).
find_library(PSXR_DIORAMA_VULKAN_LIB NAMES vulkan)
if(PSXR_DIORAMA_VULKAN_LIB)
	add_executable(fill_hidden_gpu_test tests/fill_hidden_gpu_test.cpp)
	target_link_libraries(fill_hidden_gpu_test PRIVATE psxr_vr ${PSXR_DIORAMA_VULKAN_LIB})
	if(NOT MSVC)
		target_compile_options(fill_hidden_gpu_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
	endif()
	add_test(NAME fill_hidden_gpu COMMAND fill_hidden_gpu_test)
endif()

# A libretro core that hands over five layers (backdrop, two planes, sprites, HUD) through
# RETRO_ENVIRONMENT_PSXR_SET_LAYERS, to prove the Diorama without the real cores' layer split.
add_library(psxr_diorama_test_libretro MODULE tests/diorama_test_core.cpp)
target_include_directories(psxr_diorama_test_libretro PRIVATE
	"${PSXR_ROOT}/3rdparty/libretro"
	"${PSXR_ROOT}/3rdparty/vulkan/include"
	"${PSXR_ROOT}/src")
set_target_properties(psxr_diorama_test_libretro PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden)
if(NOT MSVC)
	target_compile_options(diorama_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
	target_compile_options(psxr_diorama_test_libretro PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()
