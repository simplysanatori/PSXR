# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# psxr_libretro: the libretro frontend (libretro_frontend.h): the shared Vulkan device and one core at a time on
# its own thread, its frames on the VR module's screen, CoreControl. psxr-vrhost (src/vr/host) runs it.
add_library(psxr_libretro STATIC
	libretro_core.cpp
	vr_calls.cpp
	vr_calls.h
	vulkan_device.cpp)
target_include_directories(psxr_libretro PUBLIC
	"${PSXR_ROOT}/3rdparty/libretro"
	"${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(psxr_libretro PUBLIC psxr_vr psxr_vr_audio Threads::Threads ${CMAKE_DL_LIBS})
target_link_libraries(psxr_libretro PRIVATE psxr_vr_png) # screenshots
target_link_libraries(psxr_libretro PRIVATE psxr_vr_autosave) # PSXR next-controls: autosaves' pictures
target_link_libraries(psxr_libretro PRIVATE psxr_vr_mods_bus) # PSXR next-memory: the preload stop's toast
target_link_libraries(psxr_libretro PRIVATE psxr_vr_achievements) # the progress in a state, Hardcore Mode's rules
