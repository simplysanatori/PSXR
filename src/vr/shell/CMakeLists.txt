# The games: serials from the discs (disc_id.h) and the Games tab's list from the folders
# (game_scan.h). No XR or Vulkan: tested on its own.
add_library(psxr_vr_games STATIC disc_id.cpp disc_id.h game_scan.cpp game_scan.h)
target_link_libraries(psxr_vr_games PUBLIC psxr_vr_menu psxr_vr_settings ZLIB::ZLIB Threads::Threads)
target_include_directories(psxr_vr_games PUBLIC "${PSXR_ROOT}/src")
if(NOT MSVC)
	target_compile_options(psxr_vr_games PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()
add_executable(disc_id_test tests/disc_id_test.cpp)
target_link_libraries(disc_id_test PRIVATE psxr_vr_games)
add_test(NAME disc_id COMMAND disc_id_test)

# The session's hooks: the pad, the VR menu, the beam (vr_shell.h).
add_library(psxr_vr_shell STATIC vr_shell.cpp vr_shell.h screen_grab.cpp screen_grab.h screen_rig.cpp screen_rig.h)
target_link_libraries(psxr_vr_shell PUBLIC psxr_vr psxr_vr_menu psxr_vr_pointer psxr_vr_input psxr_vr_window psxr_vr_hud
	psxr_vr_png psxr_vr_games psxr_vr_shared_menu psxr_vr_vis)
# PSXR covers: a tile's Options go to the covers feed (cover_feed.h)
target_link_libraries(psxr_vr_shell PRIVATE psxr_vr_covers)
if(TARGET psxr_vr_padart)
	target_link_libraries(psxr_vr_shell PRIVATE psxr_vr_padart)
	target_compile_definitions(psxr_vr_shell PRIVATE PSXR_HAVE_PADART)
endif()
# The Controls tab's bindings half: Edit Controls, the table PadFilter reads.
target_link_libraries(psxr_vr_shell PRIVATE psxr_vr_controls)
if(NOT MSVC)
	target_compile_options(psxr_vr_shell PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()
