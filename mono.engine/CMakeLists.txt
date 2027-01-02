# mono.engine holds libraries and nothing else, and is never a product.
#
# No main.cpp lives under here and nothing ships from it on its own. Every
# program selects the subset of modules it needs, and mono.tools/architecture/
# checks the real graph against that table.
#
# Each module carries its own tests/ and its own AGENTS.md. The order below is
# the layer order, for reading - CMake resolves the real graph from each
# module's DEPS.

# The `sims` presets configure the modules `deform` stands on and nothing else,
# so work on physics and cloth never configures a renderer, a VM or a program.
# `world`, `assets` and the graph modules are here because `scene`, `deform` and
# `procedural` link them; mono_check_all_tiers stops the configure if one is
# missing.
if(MONO_SIMS_ONLY)
	foreach(module IN ITEMS
			core graphcore parallel wormhole testing ecs procedural ang world
			collision spatial scene assets physics deform)
		add_subdirectory(${module})
	endforeach()
	return()
endif()

add_subdirectory(core)      # L0 platform · L1 values      [shared]
add_subdirectory(graphcore) # L2 bounded graph declarations [shared]
add_subdirectory(parallel)  # L2 jobs and threads          [shared]
add_subdirectory(wormhole)  # L2 wormhole surface, march, lens table, riders [shared]
add_subdirectory(testing)   # L3 owned scenario observations and checks [shared]
add_subdirectory(ecs)       # L3 storage                   [shared]
add_subdirectory(computegraph) # L3 typed buffer compute plans [shared]
add_subdirectory(procedural) # L3 deterministic placement graphs [shared]
add_subdirectory(ang)       # L3 arbitrary node graphs: model, run, observe [shared]
add_subdirectory(world)     # L4 universe, worlds, ticking  [shared]
add_subdirectory(angview)   # L4 headless node graph view and themes [shared]
add_subdirectory(collision) # L5 hulls and triangle soups   [shared]
add_subdirectory(spatial)   # L6 where things are            [shared]
add_subdirectory(scene)     # L7 what a thing in a world is [shared]
add_subdirectory(gui)       # L7 what a 2D thing is         [shared]
add_subdirectory(assets)    # L8 content addressing         [shared]
add_subdirectory(physics)   # L8 shapes, integration, pairs [shared]
add_subdirectory(effects)   # L8 particles, beams, trails  [shared]
add_subdirectory(weather)   # L8 deterministic weather and timelines [shared]
add_subdirectory(vegetation) # L8 plants grown from recipes  [shared]
add_subdirectory(inputactions) # L8 named typed actions over normalized controls [shared]
add_subdirectory(imagecodec) # L8 bounded RGBA8, PNG and JPEG [shared]
add_subdirectory(audiocodec) # L8 byte decoders and sample values [shared]
add_subdirectory(videocodec) # L8 checked MPEG-1 video to pictures [shared]
add_subdirectory(water)     # L9 waves, water bodies, buoyancy, shallow water [shared]
add_subdirectory(deform)    # L9 cloth lattices and soft bodies [shared]
add_subdirectory(script)    # L9 what a script may name, with no VM in it [shared]
add_subdirectory(bakegraph) # L9 what a bake pipeline is, with no decoders [shared]
add_subdirectory(imagegraph) # L9 bounded static 2D images [shared]
add_subdirectory(bake)      # L9 importing and baking content [shared]
add_subdirectory(graph)     # L9 what is drawn, before binding [shared]
add_subdirectory(scriptluau) # L10 the Luau adapter        [shared]
add_subdirectory(scriptjs)  # L10 the QuickJS adapter      [shared]
add_subdirectory(scripthost) # L11 which VM to open        [shared]
add_subdirectory(game)      # L12 what a game file is      [shared]
add_subdirectory(examples)  # L12 the example scene        [shared]
add_subdirectory(net)       # L11 transport and authority   [shared]
add_subdirectory(delivery)  # L11 fetching content          [shared]
add_subdirectory(replication) # L12 what the wire means     [shared]
add_subdirectory(dashboard) # L12 the profilers as a page in a browser [shared]
add_subdirectory(datastore) # L12 remote persistence providers [shared]
add_subdirectory(control)   # L13 the control surface      [shared]

# The presentation half of L12, configured only when something links it.
#
# Without this guard the `server` preset would still compile SDL and still need
# a shader compiler, and "the server contains no graphics stack" would be a
# claim about the link line rather than about the build. A server machine may
# have neither installed, and the only way to be sure that works is to not
# configure them.
if(MONO_BUILD_CLIENT)
	add_subdirectory(audio)   # L12 mixer graph, spatialisation [client]
	add_subdirectory(input)   # L12 devices, action mapping  [client]
	add_subdirectory(resources) # L11 the engine's built-in GLSL [client]
	add_subdirectory(msl)     # L11 SPIR-V to Metal Shading Language [client]
	add_subdirectory(render)  # L12 RHI, render nodes        [client]
	add_subdirectory(ui)      # L12 the editor's toolkit     [client]
endif()

# The hosting half of L12, configured only when something links it. The mirror
# of the guard above: a client machine has no hosts to admit.
if(MONO_BUILD_SERVER)
	add_subdirectory(orchestration) # L12 hosts on other machines [server]
endif()
