# PSXR PS1 libretro core: DuckStation's core/util/common behind a libretro frontend of our own.

# LayerBuckets (the 2D layer split's draw buckets): standalone, shared with Boto VR, with its unit tests.
add_library(psxr-layer-buckets STATIC layer_buckets.cpp layer_buckets.h)
set_target_properties(psxr-layer-buckets PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(psxr-layer-buckets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
add_executable(psxr_layer_buckets_test layer_buckets_test.cpp)
target_link_libraries(psxr_layer_buckets_test PRIVATE psxr-layer-buckets)
set_target_properties(psxr_layer_buckets_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME psxr_layer_buckets_test COMMAND psxr_layer_buckets_test)

add_library(psxr-libretro SHARED
  host_backends.cpp
  libretro_core.cpp
  immersive.cpp
  immersive.h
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
target_link_options(psxr-libretro PRIVATE
  "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/link.T"
  "-Wl,-Bsymbolic"
  "-Wl,--exclude-libs,ALL"
  "-Wl,--no-undefined"
)

add_core_resources(psxr-libretro)

add_subdirectory(test_host)
