# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR achievements: RetroAchievements for all three consoles on one rc_client (3rdparty/rcheevos,
# PCSX2's own copy; src/vr built alone adds it here).
if(NOT TARGET rcheevos)
	add_subdirectory("${PSXR_ROOT}/3rdparty/rcheevos" "${CMAKE_BINARY_DIR}/3rdparty/rcheevos" EXCLUDE_FROM_ALL)
endif()

add_library(psxr_vr_achievements STATIC
	achievement_words.h
	achievements.cpp achievements.h
	game_hash.cpp game_hash.h)
target_include_directories(psxr_vr_achievements PUBLIC "${PSXR_ROOT}/src" PRIVATE "${PSXR_ROOT}/3rdparty/rcheevos/src")
target_compile_features(psxr_vr_achievements PUBLIC cxx_std_20)
target_link_libraries(psxr_vr_achievements PUBLIC vr_shared_menu psxr_vr_log psxr_vr_settings
	PRIVATE rcheevos psxr_vr_audio psxr_vr_covers psxr_vr_games psxr_vr_mods_backend psxr_vr_online Threads::Threads)
if(NOT MSVC)
	target_compile_options(psxr_vr_achievements PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

# Against a made-up server on this machine (tests/fake_ra.py).
if(NOT ANDROID)
	find_package(Python3 COMPONENTS Interpreter)
	add_executable(achievements_test tests/achievements_test.cpp)
	target_link_libraries(achievements_test PRIVATE psxr_vr_achievements psxr_vr_online psxr_vr_png)
	if(Python3_Interpreter_FOUND)
		add_test(NAME achievements COMMAND ${Python3_EXECUTABLE} -I
			"${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_ra.py" --run $<TARGET_FILE:achievements_test>)
		set_tests_properties(achievements PROPERTIES TIMEOUT 180)
	endif()
endif()
