# Which hashed input changed when ccache missed an object it had already stored.
#
# A library plus a thin executable, the same shape as `deadcode`: parsing and
# comparing ccache's debug dumps are pure functions a Catch2 suite can hold, and
# `main` only finds the files. Written after GCC's nondeterministic `.gch` filled
# a 60 GB cache; see the PCH note beside the ccache launcher in CMakeLists.txt.
#
# The library links nothing. The executable links `Engine::core` for
# `Arguments`. `shared` tier, and unconditional: it reads text files.

mono_add_library(cachemiss
	TIER shared
	NAMESPACE Tool
)

add_executable(cachemiss app/main.cpp)
target_link_libraries(cachemiss PRIVATE Tool::cachemiss Engine::core)
target_compile_options(cachemiss PRIVATE ${MONO_COMPILE_OPTIONS})

set_target_properties(cachemiss PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/tools")
