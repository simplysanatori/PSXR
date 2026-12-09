# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The VR menu: content, layout and drawing (Material 3 on the canvas, Azahar VR's
# src/frame_xr/menu). No OpenXR, Vulkan or core dependencies, so it builds and is tested on its
# own; menu_dump draws every tab to PNG. md3_fonts.h is generated in Azahar VR
# (steam-frame/dev/make-md3-fonts.py); the fonts' licences are in licenses/.
add_library(psxr_vr_menu STATIC
	badge_seal.h
	crash_note.h
	grid_focus.h
	list_scroll.cpp
	list_scroll.h
	md3.cpp
	md3.h
	md3_fonts.h
	name_chip.h
	swkbd_model.cpp
	swkbd_model.h
	swkbd_view.cpp
	swkbd_view.h
	toast_fit.h)
target_link_libraries(psxr_vr_menu PUBLIC psxr_vr_ui)
target_compile_features(psxr_vr_menu PUBLIC cxx_std_20)
