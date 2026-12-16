# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR's window in VR: Azahar VR's mirror panel (the Qt window's picture, the beams' clicks, the
# stick's wheel, B back) and the headset keyboard under it (src/vr/keyboard), on PSXR's overlay
# seam (frame_xr_shim.h). No Qt, OpenXR calls or Vulkan here: the Qt side is pcsx2-qt/PSXR's
# FrameMirror. Built everywhere; only a Qt side turns it on (Android has none).
add_library(psxr_vr_window STATIC
	mirror_panel.cpp mirror_panel.h window_panel.cpp window_panel.h frame_xr_shim.h
	../keyboard/art.cpp ../keyboard/art.h ../keyboard/keyboard.h
	../keyboard/keyboard_panel.cpp ../keyboard/keyboard_panel.h
	../keyboard/layout.cpp ../keyboard/layout.h
	../keyboard/phys_keyboard.cpp ../keyboard/phys_keyboard.h)
target_link_libraries(psxr_vr_window PUBLIC psxr_vr_headers vr_shared_menu psxr_vr_log psxr_vr_pointer)
target_include_directories(psxr_vr_window PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_window PUBLIC cxx_std_20)
