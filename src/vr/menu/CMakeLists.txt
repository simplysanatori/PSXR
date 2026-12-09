# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The VR menu: content, layout and drawing (Material 3 on the canvas, Azahar VR's
# src/frame_xr/menu). No OpenXR, Vulkan or core dependencies, so it builds and is tested on its
# own; menu_dump draws every tab to PNG. md3_fonts.h is generated in Azahar VR
# (steam-frame/dev/make-md3-fonts.py); the fonts' licences are in licenses/.
add_library(psxr_vr_menu STATIC
	badge_seal.h
	cover_art.cpp
	cover_art.h
	crash_note.h
	games_snapshot.cpp
	games_snapshot.h
	games_tab.cpp
	games_tab.h
	grid_focus.h
	list_scroll.cpp
	list_scroll.h
	md3.cpp
	md3.h
	md3_fonts.h
	menu_controller.cpp
	menu_controller.h
	menu_renderer.cpp
	menu_renderer.h
	menu_settings.cpp
	menu_settings_3d.cpp
	menu_settings.h
	name_chip.h
	swkbd_model.cpp
	swkbd_model.h
	swkbd_view.cpp
	swkbd_view.h
	toast_fit.h
	vr_menu.cpp
	vr_menu.h
	# PSXR foveation: its rows (they write through menu_settings.cpp's WriteSetting)
	../foveation/foveation_rows.cpp)
target_link_libraries(psxr_vr_menu PUBLIC psxr_vr_ui psxr_vr_settings psxr_vr_post_cpu psxr_vr_framegen_cpu Threads::Threads)
target_link_libraries(psxr_vr_menu PUBLIC psxr_vr_foveation) # PSXR foveation
target_compile_features(psxr_vr_menu PUBLIC cxx_std_20)

add_executable(menu_controller_test tests/menu_controller_test.cpp)
target_link_libraries(menu_controller_test PRIVATE psxr_vr_menu)
add_test(NAME menu_controller COMMAND menu_controller_test)

add_executable(menu_renderer_test tests/menu_renderer_test.cpp)
target_link_libraries(menu_renderer_test PRIVATE psxr_vr_menu)
add_test(NAME menu_renderer COMMAND menu_renderer_test)
