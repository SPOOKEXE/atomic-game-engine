# Sources compiled more than once, inside one build tree or across several.
#
# A library plus a thin executable, the same shape as `cachemiss`: splitting
# Ninja's command lines and comparing ccache keys are pure functions a Catch2
# suite can hold, and `main` only asks Ninja and reads unity sources.
#
# Static on purpose: `ninja -t commands` prints what a build would run without
# running it, so the answer needs a configured tree, not a built one.
# `just build-profile` and `just cachemiss` answer the questions that do need
# a build (what ran, what missed).
#
# The library links `Tool::sourcecheck` for its lexer, which tells a macro or an
# include from the same text in a comment or a string. The executable links
# `Engine::core` for `Arguments` and `Engine::parallel` for `Capture`. `shared` tier.

mono_add_library(buildoverlap
	TIER shared
	NAMESPACE Tool
	DEPS Tool::sourcecheck
)

add_executable(buildoverlap app/main.cpp)
target_link_libraries(buildoverlap PRIVATE Tool::buildoverlap Engine::core Engine::parallel)
target_compile_options(buildoverlap PRIVATE ${MONO_COMPILE_OPTIONS})

set_target_properties(buildoverlap PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/tools")

# Part of `all`, so a build that would compile the same code twice fails with
# every cause listed. It reads this tree's own Ninja file, which is rewritten
# when a source or a flag is added, and the depfile names every source it read.
# A cross-compiled tool cannot run here; the native presets cover its sources.
if(CMAKE_GENERATOR STREQUAL "Ninja" AND NOT CMAKE_CROSSCOMPILING)
	set(overlap_stamp "${CMAKE_CURRENT_BINARY_DIR}/overlap-check.stamp")
	add_custom_command(
		OUTPUT "${overlap_stamp}"
		COMMAND buildoverlap --check
			--stamp "${overlap_stamp}" --depfile "${overlap_stamp}.d" "${CMAKE_BINARY_DIR}"
		DEPENDS buildoverlap "${CMAKE_BINARY_DIR}/build.ninja"
		DEPFILE "${overlap_stamp}.d"
		COMMENT "Checking nothing compiles twice"
		VERBATIM)
	add_custom_target(overlap_check ALL DEPENDS "${overlap_stamp}")
endif()
