# Headless libretro test host: one Vulkan instance and device, any number of cores in turn (see the header comment in
# psxr_test_host.cpp). Links nothing of the cores (it dlopens them). Uses the system/sysroot Vulkan headers (1.4) for
# the feature structs, not dep/vulkan.
add_executable(psxr_test_host psxr_test_host.cpp)
target_include_directories(psxr_test_host PRIVATE
  "${CMAKE_SOURCE_DIR}/dep/libretro-common/include"
)
target_link_libraries(psxr_test_host PRIVATE ZLIB::ZLIB ${CMAKE_DL_LIBS})
