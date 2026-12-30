# Bakes the map of a round body into a file, and draws pictures of it on the CPU.
#
# The bake is `scene/planets/PlanetBake.hpp`. What is here is which numbers to hand it, and
# pictures that show whether the result reads as a world.
#
# `shared` tier: it links no device, so it runs on a server without one.
mono_add_library(planetbake
	TIER shared
	NAMESPACE Tool
	DEPS
		Engine::core
		Engine::imagecodec
		Engine::parallel
		Engine::scene
)

add_executable(planetbake app/main.cpp)
target_link_libraries(planetbake PRIVATE Tool::planetbake Engine::core Engine::parallel Engine::scene)
target_compile_options(planetbake PRIVATE ${MONO_COMPILE_OPTIONS})

set_target_properties(planetbake PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/tools")
