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

enable_testing()
# Azahar's Frame Generation tests and PSXR's (a stand-in DLL; nothing of Lossless Scaling).
add_executable(frame_gen_logic_test tests/frame_gen_logic_test.cpp)
target_link_libraries(frame_gen_logic_test PRIVATE psxr_vr_framegen_cpu)
add_test(NAME frame_gen_logic COMMAND frame_gen_logic_test)
