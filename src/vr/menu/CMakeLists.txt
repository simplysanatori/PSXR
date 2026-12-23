# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR's settings rows (menu_settings: keys, scopes, choices; the Qt pages and the VR menu's
# adapter read them). The VR menu itself and its keyboard are Azahar VR's, shared
# (src/vr_shared, vr/shared_menu). The md3 fonts' licences are in licenses/.
add_library(psxr_vr_menu STATIC
	crash_note.h
	menu_settings.cpp
	menu_settings_3d.cpp
	menu_settings.h
	toast_fit.h
	# PSXR foveation: its rows (they write through menu_settings.cpp's WriteSetting)
	../foveation/foveation_rows.cpp)
target_link_libraries(psxr_vr_menu PUBLIC psxr_vr_ui psxr_vr_settings psxr_vr_post_cpu psxr_vr_framegen_cpu Threads::Threads)
target_link_libraries(psxr_vr_menu PUBLIC psxr_vr_foveation) # PSXR foveation
target_compile_features(psxr_vr_menu PUBLIC cxx_std_20)
