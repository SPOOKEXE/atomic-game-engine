# L9. Water: waves, water bodies, buoyancy and shallow water.
#
# Above `physics`, because what floats is a physics body, and above `weather`,
# because rain and wind are read from it. `script` reaches this laterally to bind
# the instance methods; nothing here knows a script or a renderer exists.
mono_add_library(water
	TIER shared
	DEPS
		Engine::core
		Engine::ecs
		Engine::parallel
		Engine::physics
		Engine::scene
		Engine::spatial
		Engine::weather
)

# A server and its clients make the same `ShoreMap` and never compare it, so no
# compiler may fuse its sums or those of the settings it is made from.
if(MSVC)
	set_source_files_properties(src/ShoreMap.cpp src/Shores.cpp PROPERTIES COMPILE_OPTIONS "/fp:precise")
else()
	set_source_files_properties(src/ShoreMap.cpp src/Shores.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

option(MONO_FUZZ_WATER "Build the saved water region reader with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_WATER)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_WATER requires Clang with libFuzzer")
	endif()
	# Compile the reader and the step directly, so the sanitizers and the coverage reach them.
	add_executable(fuzz_water_region fuzz/Region.cpp src/WaterRegion.cpp src/ShallowWater.cpp)
	target_include_directories(fuzz_water_region PRIVATE include)
	target_link_libraries(fuzz_water_region PRIVATE Engine::water)
	target_compile_options(fuzz_water_region PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
	target_link_options(fuzz_water_region PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_water_region PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()
