# The runtime API reference dump tool.
#
# Outputs the complete TOML reference for registered ECS components, classes,
# properties, enums, and shared script methods. The registries own the facts,
# so this target links each module that registers one rather than maintaining a
# second list in a document.
#
# Everything here is `shared` so this builds in a `server` preset.
add_executable(schemadump app/main.cpp)
target_link_libraries(schemadump PRIVATE
	Engine::core
	Engine::ecs
	Engine::world
	Engine::scene
	Engine::gui
	Engine::physics
	Engine::effects
	Engine::inputactions
	Engine::vegetation
	Engine::graph
	Engine::script
	Engine::replication
)
target_compile_options(schemadump PRIVATE ${MONO_COMPILE_OPTIONS})

set_target_properties(schemadump PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/tools"
)
