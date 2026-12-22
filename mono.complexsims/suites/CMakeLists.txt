# The engine's own physics and deform suites, against the engine's own code.
#
# Every preset with tests or benchmarks builds them, under the names they had
# inside `mono.engine`: test_physics, test_deform, bench_physics, bench_deform.
# The `sims` presets build them with nothing above `deform` configured.
#
# The `sims` target is all of it: `cmake --build --preset sims --target sims`.
add_subdirectory(physics)
add_subdirectory(deform)

add_custom_target(sims)
foreach(suite IN ITEMS test_physics test_deform bench_physics bench_deform)
	if(TARGET ${suite})
		add_dependencies(sims ${suite})
	endif()
endforeach()
