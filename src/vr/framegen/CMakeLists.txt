# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR frame gen: Azahar VR's Frame Generation (Lossless Scaling Frame Generation, adapted from
# Eden and lsfg-vk, GPL-3.0-or-later) on the shared VR host. The shaders are read at run time from
# the player's own Lossless.dll; nothing of it is bundled.
# - psxr_vr_framegen_cpu: the pacer and states (frame_gen_logic.h), the DLL reader (lsfg_dll.c),
#   Import Lossless.dll and where the DLL is (dll_files.*). No Vulkan: the menu and tests use it.
# - The runner (frame_gen.cpp, lsfg_chain.c) and the session hook go into psxr_vr.

add_library(psxr_vr_framegen_cpu STATIC
	dll_files.cpp dll_files.h frame_gen_logic.h lsfg_import.cpp lsfg/lsfg.h lsfg/lsfg_dll.c)
target_include_directories(psxr_vr_framegen_cpu PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_framegen_cpu PUBLIC cxx_std_20)
target_link_libraries(psxr_vr_framegen_cpu PUBLIC psxr_vr_log Threads::Threads)
target_sources(psxr_vr PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/frame_gen.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/lsfg/lsfg_chain.c"
	"${CMAKE_CURRENT_SOURCE_DIR}/session_frame_gen.cpp")
target_link_libraries(psxr_vr PUBLIC psxr_vr_framegen_cpu)

enable_testing()
# Azahar's Frame Generation tests and PSXR's (a stand-in DLL; nothing of Lossless Scaling).
add_executable(frame_gen_logic_test tests/frame_gen_logic_test.cpp)
target_link_libraries(frame_gen_logic_test PRIVATE psxr_vr_framegen_cpu)
add_test(NAME frame_gen_logic COMMAND frame_gen_logic_test)
# The stand-in DLL for host runs (tests only; not installed).
add_executable(psxr-fake-lossless-dll tests/write_fake_dll.cpp)
target_include_directories(psxr-fake-lossless-dll PRIVATE "${PSXR_ROOT}/src")
target_compile_features(psxr-fake-lossless-dll PRIVATE cxx_std_20)
# The chain with the player's own Lossless.dll (PSXR_LSFG_DLL; skipped without it) on a made-up
# stereo scene: real pixels, the order, both eyes alike, GPU time.
add_executable(lsfg_real_test tests/lsfg_real_test.cpp lsfg/lsfg_chain.c)
target_link_libraries(lsfg_real_test PRIVATE psxr_vr_framegen_cpu psxr_vr_headers ${CMAKE_DL_LIBS})
add_test(NAME lsfg_real COMMAND lsfg_real_test)
