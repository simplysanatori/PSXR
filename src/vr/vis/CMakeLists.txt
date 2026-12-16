# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR next-visuals: what the player sees besides the screen and the menu, from Azahar VR's
# frame_xr/vis: the stats panel (In Front, beside the menu, On Wrist). Its drawing and places are
# the shared files (src/vr_shared frame_xr/vis panel_art, stats_place, stats_rows); the art and
# the placing per frame are copied from Azahar's panels.cpp and visuals.cpp here.
add_library(psxr_vr_vis STATIC stats_panel.cpp stats_panel.h stats_overlay.cpp stats_overlay.h)
target_link_libraries(psxr_vr_vis PUBLIC vr_shared_menu psxr_vr_headers psxr_vr_settings PRIVATE psxr_vr_log)
target_include_directories(psxr_vr_vis PUBLIC "${PSXR_ROOT}/src")
if(NOT MSVC)
	target_compile_options(psxr_vr_vis PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()
