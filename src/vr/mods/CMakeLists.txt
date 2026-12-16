# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR mods: the Mods tab (Azahar VR's Cheats, Mods and Textures) and what it downloads and
# applies. The tab's drawing and its bus go into the menu library (the menu draws and works it);
# the service (catalogue, downloads, cheats, packs, disc patches) is psxr_vr_mods.
target_sources(psxr_vr_menu PRIVATE
	mods_bus.h
	mods_draw.cpp
	mods_draw.h
	mods_menu.cpp
	mods_menu.h
	mods_text.cpp
	mods_view.h)

# The disc patch appliers on their own (disc_patch.h): no network or menu, so the tests and the
# command-line tool build without the rest of the service.
add_library(psxr_vr_disc_patch STATIC disc_patch.cpp)
target_include_directories(psxr_vr_disc_patch PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_disc_patch PUBLIC cxx_std_20)
target_link_libraries(psxr_vr_disc_patch PRIVATE ZLIB::ZLIB)
if(NOT MSVC)
	target_compile_options(psxr_vr_disc_patch PRIVATE -Wall -Wextra)
endif()

# psxr-disc-patch: apply, remove, detect and the sector check from the command line.
add_executable(psxr-disc-patch disc_patch_tool.cpp)
target_link_libraries(psxr-disc-patch PRIVATE psxr_vr_disc_patch)

add_executable(disc_patch_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/disc_patch_test.cpp")
target_link_libraries(disc_patch_test PRIVATE psxr_vr_disc_patch ZLIB::ZLIB)
add_test(NAME disc_patch COMMAND disc_patch_test)
