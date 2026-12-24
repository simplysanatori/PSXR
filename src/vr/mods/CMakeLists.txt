# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR mods: the Mods tab's service (Azahar VR's Cheats, Mods and Textures, drawn by the shared
# menu in src/vr_shared): the catalogue, downloads, cheats, packs and disc patches.

# The disc patch appliers on their own (disc_patch.h): no network or menu, so the tests and the
# command-line tool build without the rest of the service.
add_library(psxr_vr_disc_patch STATIC disc_patch.cpp)
target_include_directories(psxr_vr_disc_patch PUBLIC "${PSXR_ROOT}/src")
target_compile_features(psxr_vr_disc_patch PUBLIC cxx_std_20)
target_link_libraries(psxr_vr_disc_patch PRIVATE ZLIB::ZLIB)
if(NOT MSVC)
	target_compile_options(psxr_vr_disc_patch PRIVATE -Wall -Wextra)
endif()

# psxr-disc-patch: apply, remove, detect and the sector check from the command line.
add_executable(psxr-disc-patch disc_patch_tool.cpp)
target_link_libraries(psxr-disc-patch PRIVATE psxr_vr_disc_patch)

add_executable(disc_patch_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/disc_patch_test.cpp")
target_link_libraries(disc_patch_test PRIVATE psxr_vr_disc_patch ZLIB::ZLIB)
add_test(NAME disc_patch COMMAND disc_patch_test)

# PSXR next-files: Azahar's preload budget (Preload's rules and question, header only), its test
add_executable(preload_budget_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/preload_budget_test.cpp")
target_include_directories(preload_budget_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_test(NAME preload_budget COMMAND preload_budget_test)

# PSXR: the driver option for the games drawn straight to memory (header only), its test
add_executable(direct_drawing_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/direct_drawing_test.cpp")
target_include_directories(direct_drawing_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_test(NAME direct_drawing COMMAND direct_drawing_test)

# The service's backend: HTTPS (libcurl on the desktop and the Frame, HttpsURLConnection through
# JNI on Android), archives (the tree's libzip for zips everywhere; libarchive for 7z and rar), the
# catalogue, the cheat index and cheat files, texture packs, a CHD's serial (libchdr).
if(ANDROID)
	set(PSXR_MODS_HTTP http_android.cpp)
else()
	find_package(CURL REQUIRED)
	set(PSXR_MODS_HTTP http_curl.cpp)
endif()
# Android: build-native.sh's deps have no libarchive, so 7z and rar aren't opened there (archive.cpp
# says "Unsupported Archive"); the desktop and the Frame need it.
if(ANDROID)
	find_package(LibArchive)
else()
	find_package(LibArchive REQUIRED)
endif()
# libzip, libchdr and lzma from the tree: the PCSX2 tree adds them (cmake/SearchForStuff.cmake);
# src/vr on its own (Android's host) adds them here, with zstd from the deps.
if(NOT TARGET zip OR NOT TARGET libchdr)
	list(APPEND CMAKE_MODULE_PATH "${PSXR_ROOT}/cmake")
	find_package(Zstd REQUIRED)
	if(NOT TARGET LZMA::LZMA)
		add_subdirectory("${PSXR_ROOT}/3rdparty/lzma" "${CMAKE_BINARY_DIR}/3rdparty/lzma" EXCLUDE_FROM_ALL)
	endif()
	if(NOT TARGET libchdr)
		add_subdirectory("${PSXR_ROOT}/3rdparty/libchdr" "${CMAKE_BINARY_DIR}/3rdparty/libchdr" EXCLUDE_FROM_ALL)
	endif()
	if(NOT TARGET zip)
		add_subdirectory("${PSXR_ROOT}/3rdparty/libzip" "${CMAKE_BINARY_DIR}/3rdparty/libzip" EXCLUDE_FROM_ALL)
	endif()
endif()
# Turn Back On: Azahar VR's crash guard (src/vr_shared/core/mods, as it is; the host's common/ for
# its atomic write, user folder and log) and when PSXR marks and clears (crash_watch.h).
add_library(psxr_vr_crash_watch STATIC crash_watch.cpp crash_watch.h
	"${PSXR_ROOT}/src/vr_shared/core/mods/crash_guard.cpp")
target_include_directories(psxr_vr_crash_watch PUBLIC "${PSXR_ROOT}/src"
	"${PSXR_ROOT}/src/vr/shared_menu/host" "${PSXR_ROOT}/src/vr_shared")
target_compile_features(psxr_vr_crash_watch PUBLIC cxx_std_20)
target_link_libraries(psxr_vr_crash_watch PUBLIC psxr_vr_log fmt::fmt)
add_executable(crash_watch_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/crash_watch_test.cpp"
	"${PSXR_ROOT}/src/vr/tests/catch2/catch_main.cpp")
target_include_directories(crash_watch_test PRIVATE "${PSXR_ROOT}/src/vr/tests/catch2")
target_link_libraries(crash_watch_test PRIVATE psxr_vr_crash_watch)
add_test(NAME crash_watch COMMAND crash_watch_test)

add_library(psxr_vr_mods_backend STATIC
	mods_util.cpp
	${PSXR_MODS_HTTP}
	archive.cpp
	catalog.cpp
	cheat_db.cpp
	chd_disc.cpp
	textures.cpp)
if(WIN32) # a pack's folder link: a junction
	target_sources(psxr_vr_mods_backend PRIVATE "${PSXR_ROOT}/src/vr_shared/common/folder_link.cpp")
endif()
target_include_directories(psxr_vr_mods_backend PRIVATE "${PSXR_ROOT}/src/vr_shared") # common/folder_link.h
target_include_directories(psxr_vr_mods_backend PUBLIC "${PSXR_ROOT}/src")
target_include_directories(psxr_vr_mods_backend PRIVATE "${PSXR_ROOT}/3rdparty/rapidjson/include")
target_compile_features(psxr_vr_mods_backend PUBLIC cxx_std_20)
target_link_libraries(psxr_vr_mods_backend PUBLIC psxr_vr_disc_patch psxr_vr_log Threads::Threads
	PRIVATE ZLIB::ZLIB psxr_vr_games libchdr zip)
target_compile_definitions(psxr_vr_mods_backend PRIVATE PSXR_HAVE_LIBZIP=1)
if(LibArchive_FOUND)
	target_link_libraries(psxr_vr_mods_backend PRIVATE LibArchive::LibArchive)
	target_compile_definitions(psxr_vr_mods_backend PRIVATE PSXR_HAVE_LIBARCHIVE=1)
endif()
if(ANDROID)
	target_link_libraries(psxr_vr_mods_backend PRIVATE log)
else()
	target_link_libraries(psxr_vr_mods_backend PRIVATE CURL::libcurl)
endif()
if(NOT MSVC)
	target_compile_options(psxr_vr_mods_backend PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

# Zips through libzip (archive.h): with the build's libarchive, and as Android builds it (libzip only).
add_executable(archive_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/archive_test.cpp")
target_link_libraries(archive_test PRIVATE psxr_vr_mods_backend zip)
add_test(NAME archive COMMAND archive_test)
add_executable(archive_zip_only_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/archive_test.cpp" archive.cpp)
target_include_directories(archive_zip_only_test PRIVATE "${PSXR_ROOT}/src")
target_compile_features(archive_zip_only_test PRIVATE cxx_std_20)
target_compile_definitions(archive_zip_only_test PRIVATE PSXR_HAVE_LIBZIP=1)
target_link_libraries(archive_zip_only_test PRIVATE zip)
add_test(NAME archive_zip_only COMMAND archive_zip_only_test)

# Between the VR menu's Mods tab and the service (mods_bus.h): the shared menu's model types only.
# PSXR next-files: cheat_codes (Add Cheat's and Install Cheat File's code forms): the menu checks a
# typed code with it, the service reads files with it.
add_library(psxr_vr_mods_bus STATIC mods_bus.cpp mods_bus.h cheat_codes.cpp cheat_codes.h)
target_include_directories(psxr_vr_mods_bus PUBLIC "${PSXR_ROOT}/src")
target_link_libraries(psxr_vr_mods_bus PUBLIC vr_shared_menu psxr_vr_log)

# PSXR next-optimize: Optimize for Frame. Azahar VR's texture pack converter and the pair's rules
# (src/vr_shared/core/custom_tex: convert, ktx_encode, optimize; vr_shared patch 0050 for PCSX2's
# KTX), astcenc and nlohmann's JSON from 3rdparty (Azahar's own copies), Azahar's two tests; PSXR's
# side is optimize_packs (the pair rows, which pack may be optimized) and the service's port of
# frame_mods_optimize.cpp. Not on Android: a pack in use is moved into place there, not linked.
if(NOT ANDROID)
	if(NOT TARGET astcenc)
		add_subdirectory("${PSXR_ROOT}/3rdparty/astcenc" "${CMAKE_BINARY_DIR}/3rdparty/astcenc" EXCLUDE_FROM_ALL)
	endif()
	set(PSXR_CUSTOM_TEX "${PSXR_ROOT}/src/vr_shared/core/custom_tex")
	add_library(vr_shared_custom_tex STATIC "${PSXR_CUSTOM_TEX}/convert.cpp"
		"${PSXR_CUSTOM_TEX}/ktx_encode.cpp" "${PSXR_CUSTOM_TEX}/optimize.cpp"
		"${PSXR_CUSTOM_TEX}/parts.cpp" "${PSXR_CUSTOM_TEX}/layers.cpp")
	# The host's common/ first (frame_product.h, atomic_file.h), then Azahar's paths. json.hpp is
	# nlohmann's here, never src/vr/vis/host's little one.
	target_include_directories(vr_shared_custom_tex PUBLIC "${PSXR_ROOT}/src/vr/shared_menu/host"
		"${PSXR_ROOT}/src/vr_shared" PRIVATE "${PSXR_ROOT}/3rdparty/nlohmann_json")
	target_compile_features(vr_shared_custom_tex PUBLIC cxx_std_20)
	target_link_libraries(vr_shared_custom_tex PUBLIC Threads::Threads PRIVATE psxr_vr_log astcenc fmt::fmt)
	if(WIN32) # folder_link.cpp
		target_link_libraries(vr_shared_custom_tex PRIVATE psxr_vr_mods_backend)
	endif()
	if(NOT MSVC)
		target_compile_options(vr_shared_custom_tex PRIVATE -w) # Azahar's files as they are
	endif()
	# pack_parts: a pack's parts and their order (Azahar's parts.*, the list the cores read); pack_layers:
	# several packs on at once (Azahar's layers.*)
	add_library(psxr_vr_optimize STATIC optimize_packs.cpp optimize_packs.h pack_parts.cpp pack_parts.h
		pack_layers.cpp pack_layers.h)
	target_include_directories(psxr_vr_optimize PUBLIC "${PSXR_ROOT}/src" PRIVATE "${PSXR_ROOT}")
	target_link_libraries(psxr_vr_optimize PUBLIC vr_shared_custom_tex psxr_vr_mods_backend PRIVATE psxr_vr_covers)
	if(NOT MSVC)
		target_compile_options(psxr_vr_optimize PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
	endif()
	foreach(t custom_tex_convert custom_tex_optimize custom_tex_parts)
		add_executable(${t}_test "${PSXR_ROOT}/src/vr_shared/tests/core/${t}.cpp"
			"${PSXR_ROOT}/src/vr/tests/catch2/catch_main.cpp")
		target_include_directories(${t}_test PRIVATE "${PSXR_ROOT}/src/vr/tests/catch2"
			"${PSXR_ROOT}/3rdparty/nlohmann_json")
		target_link_libraries(${t}_test PRIVATE vr_shared_custom_tex astcenc)
		if(NOT MSVC)
			target_compile_options(${t}_test PRIVATE -w)
		endif()
		add_test(NAME ${t} COMMAND ${t}_test)
	endforeach()
	add_executable(optimize_packs_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/optimize_packs_test.cpp"
		"${PSXR_ROOT}/src/vr/tests/catch2/catch_main.cpp")
	target_include_directories(optimize_packs_test PRIVATE "${PSXR_ROOT}/src/vr/tests/catch2")
	target_link_libraries(optimize_packs_test PRIVATE psxr_vr_optimize astcenc ZLIB::ZLIB)
	add_test(NAME optimize_packs COMMAND optimize_packs_test)
	add_executable(pack_parts_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/pack_parts_test.cpp"
		"${PSXR_ROOT}/src/vr/tests/catch2/catch_main.cpp")
	target_include_directories(pack_parts_test PRIVATE "${PSXR_ROOT}/src/vr/tests/catch2" "${PSXR_ROOT}")
	target_link_libraries(pack_parts_test PRIVATE psxr_vr_optimize astcenc ZLIB::ZLIB)
	add_test(NAME pack_parts COMMAND pack_parts_test)
	add_executable(pack_layers_test "${CMAKE_CURRENT_SOURCE_DIR}/../tests/pack_layers_test.cpp"
		"${PSXR_ROOT}/src/vr/tests/catch2/catch_main.cpp")
	target_include_directories(pack_layers_test PRIVATE "${PSXR_ROOT}/src/vr/tests/catch2" "${PSXR_ROOT}")
	target_link_libraries(pack_layers_test PRIVATE psxr_vr_optimize astcenc ZLIB::ZLIB)
	add_test(NAME pack_layers COMMAND pack_layers_test)
endif()

# The service (mods_service.h): the running game's Mods tab, and what reaches its core.
add_library(psxr_vr_mods STATIC mods_service.cpp mods_service.h)
target_include_directories(psxr_vr_mods PRIVATE "${PSXR_ROOT}/3rdparty/rapidjson/include" "${PSXR_ROOT}")
# PSXR next-files: Install from Zip's Custom Shader (shader_files) and Import Lossless.dll (dll_files)
target_link_libraries(psxr_vr_mods PUBLIC psxr_vr_mods_backend psxr_vr_mods_bus PRIVATE psxr_vr_crash_watch psxr_libretro
	psxr_vr_framegen_cpu psxr_vr_post_cpu)
if(TARGET psxr_vr_optimize) # PSXR next-optimize: Optimize for Frame (not on Android)
	target_link_libraries(psxr_vr_mods PRIVATE psxr_vr_optimize)
	target_compile_definitions(psxr_vr_mods PRIVATE PSXR_OPTIMIZE_PACKS=1)
endif()
if(NOT MSVC)
	target_compile_options(psxr_vr_mods_bus PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
	target_compile_options(psxr_vr_mods PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()
