# L9 [shared]. Authored images, named input snapshots and shared execution admission.
mono_add_library(imagegraph
	TIER shared
	# ang runs the evaluation; graphcore still compiles the authored plan.
	DEPS Engine::core Engine::graphcore Engine::ang
	VENDOR Vendor::json
)

# The build cooks the graphs of builtin_demos with this evaluator, and unoptimised it takes several
# times as long over every pixel. So a preset for debugging optimises this one file too, without the
# precompiled header, which was made with other flags.
if(NOT MONO_OPTIMISE AND NOT MSVC)
	set_source_files_properties(src/Evaluate.cpp PROPERTIES
		COMPILE_OPTIONS -O3
		SKIP_PRECOMPILE_HEADERS ON)
endif()
