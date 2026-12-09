# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The VR menu's CPU canvas: rounded shapes, image blits, the baked bitmap font and TrueType text
# (Azahar VR src/frame_xr/ui, with its vendored stb_truetype). No other dependencies.
add_library(psxr_vr_ui STATIC
	stb_truetype.cpp
	ui_canvas.cpp
	ui_canvas.h
	ui_font.h
	ui_ttf.cpp
	ui_ttf.h)

# PNG files of the canvas (the dumps).
add_library(psxr_vr_png STATIC png_write.cpp png_write.h)
target_link_libraries(psxr_vr_png PUBLIC psxr_vr_ui ZLIB::ZLIB)
# stb_truetype is vendored unchanged (MIT or public domain): its warnings are not ours.
set_source_files_properties(stb_truetype.cpp PROPERTIES COMPILE_OPTIONS "-w")
target_include_directories(psxr_vr_ui PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_ui PUBLIC cxx_std_20)
