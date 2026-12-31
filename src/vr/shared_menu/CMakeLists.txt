# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Azahar VR's VR menu, shared (src/vr_shared, byte for byte at Azahar's paths: MANIFEST), built
# with PSXR's own versions of the headers it reads from Azahar's common/ (host/common), and
# PSXR's side of it: the row table, the adapter and the input (menu_rows, menu_host, menu_panel).

set(PSXR_VR_SHARED "${PSXR_ROOT}/src/vr_shared")
file(GLOB_RECURSE PSXR_VR_SHARED_SOURCES CONFIGURE_DEPENDS "${PSXR_VR_SHARED}/frame_xr/*.cpp")
# PSXR next-picture: Use All CPU Cores (Azahar's common/cpu_affinity; the test switch from
# host/common/frame_test_switches.h).
list(APPEND PSXR_VR_SHARED_SOURCES "${PSXR_VR_SHARED}/common/cpu_affinity.cpp")
add_library(vr_shared_menu STATIC ${PSXR_VR_SHARED_SOURCES})
# The host's headers first: common/alt_core_types.h and the rest are PSXR's, not Azahar's.
target_include_directories(vr_shared_menu PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/host" "${PSXR_VR_SHARED}")
target_compile_features(vr_shared_menu PUBLIC cxx_std_20)
target_link_libraries(vr_shared_menu PUBLIC Threads::Threads)
# PSXR next-visuals: the shared files that log (vis/panel_art.cpp) write PSXR's log through PSXR's
# own common/logging/log.h (host).
target_link_libraries(vr_shared_menu PUBLIC psxr_vr_log)
# Azahar's stats rows (vis/stats_rows.cpp) format with fmt: PCSX2's, or the tree's own where src/vr
# builds alone (the Android host).
if(NOT TARGET fmt::fmt)
	add_subdirectory("${PSXR_ROOT}/3rdparty/fmt" "${CMAKE_BINARY_DIR}/3rdparty/fmt" EXCLUDE_FROM_ALL)
endif()
target_link_libraries(vr_shared_menu PUBLIC fmt::fmt)
# Azahar's files as they are: their warnings are Azahar's (stb_truetype's are stb's).
if(NOT MSVC)
	target_compile_options(vr_shared_menu PRIVATE -w)
endif()

# PSXR's side: the rows PSXR shows (menu_rows), the model and what a click does (menu_host),
# Azahar's MenuPanel input and drawing thread (menu_panel).
add_library(psxr_vr_shared_menu STATIC menu_rows.cpp menu_rows.h menu_host.cpp menu_host.h
	menu_panel.cpp menu_panel.h menu_mods.cpp menu_mods.h menu_edit.cpp menu_edit.h stats_source.cpp
	stats_source.h menu_keyboard.cpp menu_keyboard.h menu_online.cpp menu_online.h
	menu_pad.cpp menu_pad.h)
# PSXR next-files: the game keyboard over the menu (menu_keyboard) reads the physical keyboards as
# the headset keyboard does (psxr_vr_window's keyboard/phys_keyboard).
target_link_libraries(psxr_vr_shared_menu PUBLIC vr_shared_menu psxr_vr_menu psxr_vr_settings psxr_vr_log
	psxr_vr_mods_bus psxr_vr_controls psxr_vr_autosave psxr_vr_window psxr_vr_online psxr_vr_achievements
	psxr_vr_immersive_window)
target_include_directories(psxr_vr_shared_menu PUBLIC "${PSXR_ROOT}/src")
if(NOT MSVC)
	target_compile_options(psxr_vr_shared_menu PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

# The shared files are Azahar's as MANIFEST has them (refresh.py makes them, never an edit).
add_test(NAME vr_shared_manifest
	COMMAND ${CMAKE_COMMAND} -DDIR=${PSXR_VR_SHARED} -P ${PSXR_VR_SHARED}/check_manifest.cmake)

# The rows, labels, tooltips and choices PSXR shows for a PS1, PS2 and PSP game (no 3DS, DS, GBA
# or Azahar word), what each row writes, and the tabs' pictures (psxr-shared-menu-dump).
add_executable(shared_menu_test tests/shared_menu_test.cpp)
target_link_libraries(shared_menu_test PRIVATE psxr_vr_shared_menu)
add_test(NAME shared_menu COMMAND shared_menu_test)

# PSXR next-memory: Azahar VR's memory watch test (src/vr_shared/tests, Azahar's with patch 0040),
# with the few Catch2 macros it uses (src/vr/tests/catch2) and PSXR's preload budget under Azahar's
# path (host/video_core).
add_executable(mem_watch_test "${PSXR_VR_SHARED}/tests/frame_xr/mem_watch.cpp"
	"${PSXR_ROOT}/src/vr/tests/catch2/catch_main.cpp")
target_include_directories(mem_watch_test PRIVATE "${PSXR_ROOT}/src/vr/tests/catch2"
	"${CMAKE_CURRENT_SOURCE_DIR}/host" "${PSXR_VR_SHARED}" "${PSXR_ROOT}/src")
target_compile_features(mem_watch_test PRIVATE cxx_std_20)
add_test(NAME mem_watch COMMAND mem_watch_test)

# Azahar VR's Optimize test (src/vr_shared/tests), and PSXR's own: a console over 8x (patch 0070).
add_executable(optimize_probe_test "${PSXR_VR_SHARED}/tests/frame_xr/optimize_probe.cpp"
	tests/optimize_host_test.cpp "${PSXR_ROOT}/src/vr/tests/catch2/catch_main.cpp")
target_include_directories(optimize_probe_test PRIVATE "${PSXR_ROOT}/src/vr/tests/catch2")
# optimize_run.cpp's toasts and game id are the XR library's (dynamic_res.cpp)
target_link_libraries(optimize_probe_test PRIVATE psxr_vr)
add_test(NAME optimize_probe COMMAND optimize_probe_test)
