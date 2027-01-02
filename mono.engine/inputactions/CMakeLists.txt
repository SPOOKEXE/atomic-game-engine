# L8 shared. Named, typed game actions over normalized controls: the authored
# map, its compiler, the evaluator, contexts, profiles and rebinding.
#
# No SDL and no window. `input` (L12, client) turns platform events into the
# plain `PhysicalEvent` this module consumes, so a script, a bot, Studio and a
# headless test all drive actions through one path.
mono_add_library(inputactions
	TIER shared
	DEPS Engine::core Engine::ecs Engine::gui Engine::scene
	VENDOR Vendor::json
)

option(MONO_FUZZ_INPUT_ACTIONS "Build the action map and profile parsers with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_INPUT_ACTIONS)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_INPUT_ACTIONS requires Clang with libFuzzer")
	endif()
	# Compile the module's own sources so coverage reaches them.
	file(GLOB input_action_sources CONFIGURE_DEPENDS src/*.cpp)
	foreach(name IN ITEMS Map Evaluate)
		string(TOLOWER ${name} lowered)
		set(target fuzz_input_actions_${lowered})
		add_executable(${target} fuzz/${name}.cpp ${input_action_sources})
		target_include_directories(${target} PRIVATE include src)
		target_link_libraries(${target} PRIVATE Engine::inputactions Vendor::json)
		target_compile_options(${target} PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
		target_link_options(${target} PRIVATE -fsanitize=fuzzer,address,undefined)
		set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
	endforeach()
endif()
