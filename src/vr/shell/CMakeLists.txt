# The session's hooks: the pad, the VR menu, the beam (vr_shell.h).
add_library(psxr_vr_shell STATIC vr_shell.cpp vr_shell.h)
target_link_libraries(psxr_vr_shell PUBLIC psxr_vr psxr_vr_menu psxr_vr_pointer psxr_vr_input
	psxr_vr_png)
if(TARGET psxr_vr_padart)
	target_link_libraries(psxr_vr_shell PRIVATE psxr_vr_padart)
	target_compile_definitions(psxr_vr_shell PRIVATE PSXR_HAVE_PADART)
endif()
# The Controls tab's bindings half: Edit Controls, the table PadFilter reads.
target_link_libraries(psxr_vr_shell PRIVATE psxr_vr_controls)
if(NOT MSVC)
	target_compile_options(psxr_vr_shell PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()
