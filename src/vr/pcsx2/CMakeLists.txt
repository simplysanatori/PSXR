# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR desktop: the settings store in PCSX2's INI files (psxr_vr_ini), for pcsx2-qt. Only in the
# PCSX2 tree (it needs PCSX2's `common`); the standalone VR build has no PCSX2.
if(PSXR_VR_STANDALONE OR NOT TARGET common)
	return()
endif()

add_library(psxr_vr_ini STATIC ini_settings_store.cpp ini_settings_store.h)
target_link_libraries(psxr_vr_ini PUBLIC psxr_vr_settings common)

# The store on real INI files (PCSX2's INISettingsInterface), and with Qt the VR page on it: every
# row there, a change on either side shown on the other and written to the INI.
add_executable(ini_store_test tests/ini_store_test.cpp "${PSXR_ROOT}/pcsx2/INISettingsInterface.cpp")
target_include_directories(ini_store_test PRIVATE "${PSXR_ROOT}/pcsx2")
target_link_libraries(ini_store_test PRIVATE psxr_vr_ini psxr_vr_menu simpleini)
add_test(NAME ini_store COMMAND ini_store_test)
if(TARGET psxr_vr_qt)
	target_link_libraries(ini_store_test PRIVATE psxr_vr_qt psxr_vr_controls psxr_vr_shared_menu)
	target_compile_definitions(ini_store_test PRIVATE PSXR_HAVE_QT_PAGES QT_NO_KEYWORDS)
	set_tests_properties(ini_store PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
