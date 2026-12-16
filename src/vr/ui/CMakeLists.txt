# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The VR menu's CPU canvas is Azahar VR's shared one (src/vr_shared/frame_xr/ui, in
# vr_shared_menu); psxr_vr_ui names it for the targets that draw.
add_library(psxr_vr_ui INTERFACE)
target_link_libraries(psxr_vr_ui INTERFACE vr_shared_menu)
target_include_directories(psxr_vr_ui INTERFACE "${PSXR_ROOT}/src")

# PNG files of the canvas (the dumps).
add_library(psxr_vr_png STATIC png_write.cpp png_write.h)
target_link_libraries(psxr_vr_png PUBLIC psxr_vr_ui ZLIB::ZLIB)

# PSXR display: Azahar VR's toast (hud.cpp): its drawing and places.
add_library(psxr_vr_hud STATIC hud_toast.cpp hud_toast.h toast_depth.h)
target_link_libraries(psxr_vr_hud PUBLIC psxr_vr_ui psxr_vr_headers PRIVATE psxr_vr_log)
