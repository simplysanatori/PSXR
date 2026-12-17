# astcenc (Arm, Apache-2.0: LICENSE.txt), the library's sources at 5.7.1-73-gbaa27b50d, as Azahar VR
# c00087c07 has it (externals/astcenc); no command-line tool. PSXR next-optimize: Optimize for Frame
# encodes a PNG pack's textures with it (src/vr_shared/core/custom_tex/ktx_encode.cpp, which also
# decodes the PNGs with the stb_image copy in Source/ThirdParty), and PCSX2 decodes an ASTC
# replacement texture with it where the GPU samples no ASTC (GSTextureReplacementLoaders.cpp).
#
# Built as Azahar VR builds it (its externals/CMakeLists.txt): for one ISA (NEON on arm64, SSE2 on
# x86-64, none elsewhere) and with no floating-point contraction, so a texture encodes to the same
# bytes on every build.
set(ASTCENC_SRC ${CMAKE_CURRENT_SOURCE_DIR}/Source)
add_library(astcenc STATIC
	${ASTCENC_SRC}/astcenc_averages_and_directions.cpp
	${ASTCENC_SRC}/astcenc_block_sizes.cpp
	${ASTCENC_SRC}/astcenc_color_quantize.cpp
	${ASTCENC_SRC}/astcenc_color_unquantize.cpp
	${ASTCENC_SRC}/astcenc_compress_symbolic.cpp
	${ASTCENC_SRC}/astcenc_compute_variance.cpp
	${ASTCENC_SRC}/astcenc_decompress_symbolic.cpp
	${ASTCENC_SRC}/astcenc_diagnostic_trace.cpp
	${ASTCENC_SRC}/astcenc_entry.cpp
	${ASTCENC_SRC}/astcenc_find_best_partitioning.cpp
	${ASTCENC_SRC}/astcenc_ideal_endpoints_and_weights.cpp
	${ASTCENC_SRC}/astcenc_image.cpp
	${ASTCENC_SRC}/astcenc_integer_sequence.cpp
	${ASTCENC_SRC}/astcenc_mathlib.cpp
	${ASTCENC_SRC}/astcenc_mathlib_softfloat.cpp
	${ASTCENC_SRC}/astcenc_partition_tables.cpp
	${ASTCENC_SRC}/astcenc_percentile_tables.cpp
	${ASTCENC_SRC}/astcenc_pick_best_endpoint_format.cpp
	${ASTCENC_SRC}/astcenc_quantization.cpp
	${ASTCENC_SRC}/astcenc_symbolic_physical.cpp
	${ASTCENC_SRC}/astcenc_weight_align.cpp
	${ASTCENC_SRC}/astcenc_weight_quant_xfer_tables.cpp)
target_include_directories(astcenc PUBLIC ${ASTCENC_SRC} ${ASTCENC_SRC}/ThirdParty)
set_target_properties(astcenc PROPERTIES CXX_STANDARD 20 POSITION_INDEPENDENT_CODE ON)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
	target_compile_definitions(astcenc PRIVATE ASTCENC_NEON=1 ASTCENC_SVE=0 ASTCENC_SSE=0
		ASTCENC_AVX=0 ASTCENC_POPCNT=0 ASTCENC_F16C=0)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
	target_compile_definitions(astcenc PRIVATE ASTCENC_NEON=0 ASTCENC_SVE=0 ASTCENC_SSE=20
		ASTCENC_AVX=0 ASTCENC_POPCNT=0 ASTCENC_F16C=0)
else()
	target_compile_definitions(astcenc PRIVATE ASTCENC_NEON=0 ASTCENC_SVE=0 ASTCENC_SSE=0
		ASTCENC_AVX=0 ASTCENC_POPCNT=0 ASTCENC_F16C=0)
endif()
if(NOT MSVC)
	target_compile_options(astcenc PRIVATE -pthread -ffp-contract=off -fno-math-errno -w)
endif()
