# PSXR PS1 libretro core: DuckStation's core/util/common behind a libretro frontend of our own.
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
