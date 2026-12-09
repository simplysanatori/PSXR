# Headless libretro test host: makes its own Vulkan instance, lets the core pick the device through
# negotiation v2, runs frames and dumps a PNG. Links nothing of the core (it dlopens it).
add_executable(psxr_test_host psxr_test_host.cpp)
target_include_directories(psxr_test_host PRIVATE
  "${CMAKE_SOURCE_DIR}/dep/libretro-common/include"
  "${CMAKE_SOURCE_DIR}/dep/vulkan/include"
)
target_link_libraries(psxr_test_host PRIVATE ZLIB::ZLIB ${CMAKE_DL_LIBS})
