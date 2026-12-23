# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR online: RomM and SteamGridDB, with Boto VR's library (src/OnlineLibrary, byte for byte).
if(NOT TARGET OnlineLibrary)
	add_subdirectory("${PSXR_ROOT}/src/OnlineLibrary" "${CMAKE_CURRENT_BINARY_DIR}/OnlineLibrary")
endif()
add_test(NAME online_library_manifest
	COMMAND ${CMAKE_COMMAND} "-DDIR=${PSXR_ROOT}/src/OnlineLibrary" -P "${CMAKE_CURRENT_SOURCE_DIR}/check_library.cmake")

add_library(psxr_vr_online STATIC
	key_files.cpp key_files.h
	online_http.cpp online_http.h
	game_set.cpp game_set.h
	romm_session.cpp romm_session.h)
target_include_directories(psxr_vr_online PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_online PUBLIC cxx_std_20)
target_link_libraries(psxr_vr_online PUBLIC OnlineLibrary psxr_vr_log
	PRIVATE psxr_vr_mods_backend psxr_vr_games Threads::Threads)
if(NOT MSVC)
	target_compile_options(psxr_vr_online PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

# Against made-up servers on this machine (tests/fake_servers.py).
if(NOT ANDROID)
	find_package(Python3 COMPONENTS Interpreter)
	add_executable(online_test tests/online_test.cpp)
	target_link_libraries(online_test PRIVATE psxr_vr_online psxr_vr_covers psxr_vr_mods_backend psxr_vr_png)
	if(Python3_Interpreter_FOUND)
		add_test(NAME online COMMAND ${Python3_EXECUTABLE} -I
			"${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_servers.py" --run $<TARGET_FILE:online_test>)
		set_tests_properties(online PROPERTIES TIMEOUT 180)
	endif()
endif()
