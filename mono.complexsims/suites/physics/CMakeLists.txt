# The suites of `mono.engine/physics`, which may include that module's src/.
if(MONO_BUILD_TESTS)
	mono_add_tests(physics DEPS Engine::physics PRIVATE_OF engine_physics)
endif()

if(MONO_BUILD_BENCH)
	mono_add_benchmarks(physics DEPS Engine::physics PRIVATE_OF engine_physics)
endif()
