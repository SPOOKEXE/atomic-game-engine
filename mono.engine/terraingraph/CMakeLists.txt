# L6 shared. A land as a node graph, turned into steps over blocks of places.
mono_add_library(terraingraph
	TIER shared
	DEPS Engine::core Engine::parallel Engine::graphcore Engine::ang
)

# Bodies stand on what comes out, so every machine has to get the same bits: no product may be
# fused with a sum, in any file of the module.
if(MSVC)
	target_compile_options(engine_terraingraph PRIVATE "/fp:precise")
else()
	target_compile_options(engine_terraingraph PRIVATE "-ffp-contract=off")
endif()
