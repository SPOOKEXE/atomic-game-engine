# The suites of `mono.engine/deform`, which may include that module's src/.
if(MONO_BUILD_TESTS)
	mono_add_tests(deform DEPS Engine::deform PRIVATE_OF engine_deform)
endif()

if(MONO_BUILD_BENCH)
	mono_add_benchmarks(deform DEPS Engine::deform PRIVATE_OF engine_deform)
endif()
