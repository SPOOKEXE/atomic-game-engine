# Finds two code shapes `docs/CODE_BAD_PRACTICES.md` names: a chain of string
# comparisons that should be a table, and integer `case` labels or QuickJS
# `magic` arguments that should be named enumerators.
#
# A library plus a thin executable, like `linecount`: the scan is a pure
# function from source text to findings, so the suite tests it on strings.
# Advisory: it exits 0 with findings unless `--strict` is given.

mono_add_library(smellscan
	TIER shared
	NAMESPACE Tool
)

add_executable(smellscan app/main.cpp)
target_link_libraries(smellscan PRIVATE Tool::smellscan Engine::core)
target_compile_options(smellscan PRIVATE ${MONO_COMPILE_OPTIONS})

set_target_properties(smellscan PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/tools")
