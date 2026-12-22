# L8 shared. Checks, indexes and decodes video bytes. No device, no clock, no
# thread, and no file access.
mono_add_library(videocodec
	TIER shared
	DEPS
		Engine::core
	VENDOR
		Vendor::pl_mpeg
)

# Decoder.cpp compiles the vendored decoder, whose picture arithmetic on hostile
# input overflows `int`. Wrapping makes that a wrong pixel instead of undefined
# behaviour. MSVC wraps already. The file also keeps the vendor's macros out of
# a unity chunk.
set_source_files_properties(src/Decoder.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
if(NOT MSVC)
	set_source_files_properties(src/Decoder.cpp PROPERTIES COMPILE_OPTIONS -fwrapv)
endif()

option(MONO_FUZZ_VIDEO "Build the video container and picture decoder with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_VIDEO)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_VIDEO requires Clang with libFuzzer")
	endif()

	# Compiles the decoder into this target so libFuzzer instruments it.
	add_executable(fuzz_video fuzz/Video.cpp src/Clip.cpp src/Decoder.cpp)
	target_include_directories(fuzz_video PRIVATE include tests)
	target_link_libraries(fuzz_video PRIVATE Engine::core Vendor::pl_mpeg)
	target_compile_options(fuzz_video PRIVATE
		-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
	target_link_options(fuzz_video PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_video PROPERTIES
		UNITY_BUILD OFF RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()
