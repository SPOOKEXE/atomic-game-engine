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
# The library links nothing. The executable links `Engine::core` for
# `Arguments` and `Engine::parallel` for `Capture`. `shared` tier.

mono_add_library(buildoverlap
	TIER shared
	NAMESPACE Tool
)

add_executable(buildoverlap app/main.cpp)
target_link_libraries(buildoverlap PRIVATE Tool::buildoverlap Engine::core Engine::parallel)
target_compile_options(buildoverlap PRIVATE ${MONO_COMPILE_OPTIONS})

set_target_properties(buildoverlap PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/tools")
