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

# PSXR next-visuals: Show Controllers' models. The converter (core/frame_controller_models.cpp,
# the owner's GPLv3 one: SteamVR's render models from the player's own install, never shipped),
# Azahar's, in src/vr_shared; its reader (frame_xr/vis/model_file.cpp) is in vr_shared_menu with
# the rest of frame_xr. host/json.hpp: the little of nlohmann's JSON the converter uses, for this
# target only. controller_files: where the models are kept and found, lodepng reading SteamVR's
# images (3rdparty/lodepng, zlib licence).
add_library(psxr_vr_models STATIC
	"${PSXR_ROOT}/src/vr_shared/core/frame_controller_models.cpp" "${PSXR_ROOT}/src/vr_shared/core/frame_controller_models.h"
	controller_files.cpp controller_files.h
	"${PSXR_ROOT}/3rdparty/lodepng/lodepng.cpp" "${PSXR_ROOT}/3rdparty/lodepng/lodepng.h"
	host/json.hpp)
target_include_directories(psxr_vr_models PUBLIC "${PSXR_ROOT}/src/vr_shared" "${PSXR_ROOT}/src"
	PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/host" "${PSXR_ROOT}/3rdparty/lodepng")
target_link_libraries(psxr_vr_models PUBLIC vr_shared_menu PRIVATE fmt::fmt)
target_compile_features(psxr_vr_models PUBLIC cxx_std_20)
# lodepng's own warnings are lodepng's.
set_source_files_properties("${PSXR_ROOT}/3rdparty/lodepng/lodepng.cpp" PROPERTIES COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>")

add_executable(controller_models_test tests/controller_models_test.cpp)
target_link_libraries(controller_models_test PRIVATE psxr_vr_models)
target_include_directories(controller_models_test PRIVATE "${PSXR_ROOT}/3rdparty/lodepng")
add_test(NAME controller_models COMMAND controller_models_test)

# The models' pass (Vulkan and OpenXR) runs in the session: it goes into psxr_vr itself.
target_sources(psxr_vr PRIVATE controller_pass.cpp controller_pass.h)
target_link_libraries(psxr_vr PUBLIC psxr_vr_models)
