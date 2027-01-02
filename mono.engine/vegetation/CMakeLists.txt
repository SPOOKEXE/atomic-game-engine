# L8 shared. Grows plants from recipes, decides where they stand and streams them
# around the viewers. No device state: how a leaf is lit is `render`'s and the
# authored shader's.
mono_add_library(vegetation
	TIER shared
	DEPS Engine::core Engine::ecs Engine::parallel Engine::scene Engine::world
)
target_link_libraries(engine_vegetation PRIVATE Vendor::json)

# Placement is worked out on servers and on clients, and both must stand a trunk
# in the same place, so no compiler may fuse a multiply and an add.
if(MSVC)
	target_compile_options(engine_vegetation PRIVATE /fp:precise)
else()
	target_compile_options(engine_vegetation PRIVATE -ffp-contract=off)
endif()

option(MONO_FUZZ_VEGETATION "Build the species recipe parser with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_VEGETATION)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_VEGETATION requires Clang with libFuzzer")
	endif()
	# Compile the parser directly so sanitizer and coverage checks reach it.
	add_executable(fuzz_vegetation_species fuzz/Species.cpp src/SpeciesText.cpp src/Species.cpp src/SpeciesLibrary.cpp src/PlanetSpecies.cpp)
	target_include_directories(fuzz_vegetation_species PRIVATE include src)
	target_link_libraries(fuzz_vegetation_species PRIVATE Engine::vegetation Vendor::json)
	target_compile_options(fuzz_vegetation_species PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
	target_link_options(fuzz_vegetation_species PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_vegetation_species PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()
