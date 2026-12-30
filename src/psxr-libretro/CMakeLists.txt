# PSXR PS1 libretro core: DuckStation's core/util/common behind a libretro frontend of our own.

# LayerBuckets' unit tests (the 2D layer split's draw buckets: standalone, shared with Boto VR; core builds
# layer_buckets.cpp for GPU_HW).
add_executable(psxr_layer_buckets_test layer_buckets_test.cpp layer_buckets.cpp)
set_target_properties(psxr_layer_buckets_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME psxr_layer_buckets_test COMMAND psxr_layer_buckets_test)

# picture_3d.h's (how much of the picture is 3D, and whether the game is).
add_executable(psxr_picture_3d_test picture_3d_test.cpp)
set_target_properties(psxr_picture_3d_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME psxr_picture_3d_test COMMAND psxr_picture_3d_test)

# HUD Spacing's pieces (core/psxr_hud_spacing.h).
add_executable(psxr_hud_spacing_test hud_spacing_test.cpp)
target_include_directories(psxr_hud_spacing_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
set_target_properties(psxr_hud_spacing_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME psxr_hud_spacing_test COMMAND psxr_hud_spacing_test)

# Optimize for Frame's textures (core/psxr_ktx.h).
add_executable(psxr_ktx_test ktx_test.cpp)
target_include_directories(psxr_ktx_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
set_target_properties(psxr_ktx_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME psxr_ktx_test COMMAND psxr_ktx_test)

# Which file is the PS1 BIOS (core/psxr_bios_choice.h).
add_executable(psxr_bios_choice_test bios_choice_test.cpp)
target_include_directories(psxr_bios_choice_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
set_target_properties(psxr_bios_choice_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME psxr_bios_choice_test COMMAND psxr_bios_choice_test)

add_library(psxr-libretro SHARED
  host_backends.cpp
  libretro_core.cpp
  disc_control.cpp
  disc_control.h
  immersive.cpp
  immersive.h
  layers.cpp
  layers.h
  psxr_libretro_layers.h
  psxr_libretro_foveation.h
  psxr_libretro_world_scale.h
  psxr_libretro_memory.h
)

# Libretro cores are <name>_libretro.so with no "lib" prefix.
set_target_properties(psxr-libretro PROPERTIES
  OUTPUT_NAME "psxr_ps1_libretro"
  PREFIX ""
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
  LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/link.T"
)

target_include_directories(psxr-libretro PRIVATE "${CMAKE_SOURCE_DIR}/dep/libretro-common/include")
target_link_libraries(psxr-libretro PRIVATE core util common scmversion)

# Only retro_* leaves the core: nothing of DuckStation's or its static deps may collide with the host process
# (another core, the XR runtime, Qt).
# On Windows a DLL exports only what says dllexport: the same retro_*.
if(NOT WIN32)
  target_link_options(psxr-libretro PRIVATE
    "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/link.T"
    "-Wl,-Bsymbolic"
    "-Wl,--exclude-libs,ALL"
    "-Wl,--no-undefined"
  )
endif()

add_core_resources(psxr-libretro)

if(NOT WIN32) # dlopen and signals
  add_subdirectory(test_host)
endif()
