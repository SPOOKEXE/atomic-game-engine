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
		Engine::weather
)
