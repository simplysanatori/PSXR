# PSXR covers: the Games tab's covers (Azahar VR's frame_covers and frame_games, c00087c07).
add_library(psxr_vr_covers STATIC
	frame_covers.cpp frame_covers.h
	cover_png.cpp cover_png.h
	cover_feed.cpp cover_feed.h
	grid_covers.cpp grid_covers.h)
target_link_libraries(psxr_vr_covers PUBLIC vr_shared_menu psxr_vr_log psxr_vr_settings psxr_vr_online
	PRIVATE psxr_vr_mods_backend ZLIB::ZLIB)
target_compile_features(psxr_vr_covers PUBLIC cxx_std_20)

add_executable(covers_test tests/covers_test.cpp)
target_link_libraries(covers_test PRIVATE psxr_vr_covers psxr_vr_png)
add_test(NAME covers COMMAND covers_test)
