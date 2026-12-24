# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The VR menu's settings as Qt pages (psxr_vr_qt): made from the same settings table, bound to the
# same settings store, Edit Controls on the same bindings, the Games tab's folders. pcsx2-qt puts
# them in its settings window; qt_pages_test opens them and round-trips values with the VR side.
find_package(Qt6 COMPONENTS Widgets QUIET)
if(NOT Qt6Widgets_FOUND)
	message(STATUS "PSXR VR: no Qt6 Widgets, no Qt pages")
	return()
endif()

add_library(psxr_vr_qt STATIC
	achievements_page.cpp
	achievements_page.h
	edit_controls_page.cpp
	edit_controls_page.h
	games_folders_page.cpp
	games_folders_page.h
	menu_sweep.cpp
	menu_sweep.h
	online_page.cpp
	online_page.h
	pad_keyboard.cpp
	pad_keyboard.h
	pad_nav.cpp
	pad_nav.h
	pad_sweep.cpp
	pad_sweep.h
	settings_page.cpp
	settings_page.h
	store_bridge.cpp
	store_bridge.h
	vr_page.cpp
	vr_page.h)
set_target_properties(psxr_vr_qt PROPERTIES AUTOMOC ON)
# The menu's headers have a member named `slots`: Q_SIGNALS and Q_EMIT here, not the keywords.
# PRIVATE: pcsx2-qt links this and keeps its keywords (its PSXR files turn them off themselves).
target_compile_definitions(psxr_vr_qt PRIVATE QT_NO_KEYWORDS)
target_link_libraries(psxr_vr_qt PUBLIC Qt6::Widgets psxr_vr_menu psxr_vr_input psxr_vr_padart psxr_vr_controls psxr_vr_log psxr_vr_online psxr_vr_achievements)
if(NOT MSVC)
	target_compile_options(psxr_vr_qt PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

add_executable(qt_pages_test tests/qt_pages_test.cpp)
target_link_libraries(qt_pages_test PRIVATE psxr_vr_qt psxr_vr_controls psxr_vr_shared_menu)
target_compile_definitions(qt_pages_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME qt_pages COMMAND qt_pages_test)
set_tests_properties(qt_pages PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# PSXR desktop: the pad on the VR page (Azahar's sweep: every tab opens, fits, the D-pad reaches
# every control) and its steps (A on release, B back, bumpers for tabs).
add_executable(pad_sweep_test tests/pad_sweep_test.cpp)
target_link_libraries(pad_sweep_test PRIVATE psxr_vr_qt psxr_vr_controls)
target_compile_definitions(pad_sweep_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME pad_sweep COMMAND pad_sweep_test)
set_tests_properties(pad_sweep PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# PSXR online: the Online page with the pad against the fake servers (vr/online/tests): the key, the
# server, the code, the games and a download.
if(NOT ANDROID)
	find_package(Python3 COMPONENTS Interpreter QUIET)
	if(Python3_Interpreter_FOUND)
		add_executable(qt_online_test tests/qt_online_test.cpp)
		target_link_libraries(qt_online_test PRIVATE psxr_vr_qt)
		target_compile_definitions(qt_online_test PRIVATE QT_NO_KEYWORDS)
		add_test(NAME qt_online COMMAND ${Python3_EXECUTABLE} -I
			${PSXR_ROOT}/src/vr/online/tests/fake_servers.py --run $<TARGET_FILE:qt_online_test>)
		set_tests_properties(qt_online PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
		# PSXR achievements: the page and the VR menu's rows against its made-up server
		add_executable(qt_achievements_test tests/qt_achievements_test.cpp)
		target_link_libraries(qt_achievements_test PRIVATE psxr_vr_qt psxr_vr_shared_menu)
		target_compile_definitions(qt_achievements_test PRIVATE QT_NO_KEYWORDS)
		add_test(NAME qt_achievements COMMAND ${Python3_EXECUTABLE} -I
			${PSXR_ROOT}/src/vr/achievements/tests/fake_ra.py --run $<TARGET_FILE:qt_achievements_test>)
		set_tests_properties(qt_achievements PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
	endif()
endif()
