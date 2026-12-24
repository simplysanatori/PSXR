# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PSXR audio (audio_output.h): the host's sound. SDL3 on Linux (desktop, the Steam Frame), AAudio on
# Android; with neither the host runs silent. SoundTouch (3rdparty, PCSX2's) for Normal Pitch.
if(NOT TARGET pcsx2-soundtouch)
	add_subdirectory("${PSXR_ROOT}/3rdparty/soundtouch" "${CMAKE_BINARY_DIR}/3rdparty/soundtouch" EXCLUDE_FROM_ALL)
endif()

add_library(psxr_vr_audio STATIC audio_mixer.cpp audio_mixer.h audio_output.cpp audio_output.h
	play_wav.cpp play_wav.h)
target_include_directories(psxr_vr_audio PUBLIC "${PSXR_ROOT}/src")
target_link_libraries(psxr_vr_audio PUBLIC psxr_vr_settings psxr_vr_log PRIVATE pcsx2-soundtouch)
target_compile_features(psxr_vr_audio PUBLIC cxx_std_20)
if(ANDROID)
	target_link_libraries(psxr_vr_audio PRIVATE aaudio)
else()
	find_package(SDL3 CONFIG QUIET)
	if(TARGET SDL3::SDL3)
		target_link_libraries(psxr_vr_audio PRIVATE SDL3::SDL3)
		target_compile_definitions(psxr_vr_audio PRIVATE PSXR_AUDIO_SDL3)
		message(STATUS "PSXR audio: SDL3 ${SDL3_VERSION}")
	else()
		message(STATUS "PSXR audio: no SDL3, the host runs silent")
	endif()
endif()
if(NOT MSVC)
	target_compile_options(psxr_vr_audio PRIVATE -Wall -Wextra)
endif()

enable_testing()
add_executable(audio_mixer_test tests/audio_mixer_test.cpp)
target_link_libraries(audio_mixer_test PRIVATE psxr_vr_audio)
add_test(NAME audio_mixer COMMAND audio_mixer_test)
