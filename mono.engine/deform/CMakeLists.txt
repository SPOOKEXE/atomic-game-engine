# L9. Deformable bodies: XPBD cloth lattices and soft bodies.
#
# Above `physics` because a cloth particle is pushed out of real colliders, the
# exact shapes `physics` owns. `script` reaches this laterally to bind its
# instance methods; nothing here knows a script exists.
mono_add_library(deform
	TIER shared
	DEPS
		Engine::assets
		Engine::core
		Engine::ecs
		Engine::parallel
		Engine::scene
		Engine::physics
	# Cloth, soft bodies and strands each keep private per-world helpers of
	# the same names.
	NO_UNITY
		src/SoftBodySystem.cpp
		src/StrandSystem.cpp
)
