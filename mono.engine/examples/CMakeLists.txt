# L12. The example scene, and the systems that move it.
#
# Above `script` at L9, because it loads one; above `scene` at L7, because what
# a script builds is made of those components.
#
# **`shared`, and that is the whole reason this module exists.** The ring scene
# lived in `mono.client/src/Demo.cpp` and could therefore only be built by a
# client - but a scene is not a client-tier idea. A server authors the same
# world and replicates it, and the unified harness runs both halves against one.
# Moving it here is what makes `--script path.luau` mean the same thing in all
# three programs instead of three near-copies drifting apart.
#
# What stays out is the part that genuinely is per-program: a client adds a
# camera and a draw list, a server adds neither, and neither of those belongs to
# the scene.
#
# The demos live in `builtin_demos/`, one folder each. They are staged into the
# assets tree for `DemosLoader`.
mono_add_library(examples
	TIER shared
	DEPS
		Engine::core
		Engine::ecs
		Engine::scene

		# L7, `shared`. **The other class tree.** `Interface.luau` builds its HUD
		# out of `ScreenGui` and `Frame`, so `LoadScene` has to be able to
		# register the 2D tree as well as the 3D one - a loader that knew only
		# `Part` refused a shipped example with "not a registered class".
		Engine::gui

		# L8, `shared`. **The third class tree, for `gui`'s reason exactly.**
		# `Magic.luau` builds a `ParticleEmitter` per authored emitter and
		# `Particles.luau` is nothing but emitters, beams and trails, so
		# `LoadScene` has to register them - without it a shipped example threw
		# "'ParticleEmitter' is not a registered class" out of its heartbeat in
		# every program but the client, which registered them on its own path.
		Engine::effects
		Engine::inputactions
		Engine::vegetation

		# Synchronize authored colliders before startup Heartbeat when physics is prepared.
		Engine::physics
		Engine::graph

		Engine::script

		# L11. **Because a scene starts its own scripts.** `LoadScene` opens a VM
		# for the language the file's extension names, and `MakeRuntime` is the one
		# place both adapters are named - which is why this module sits at L12 since
		# v0.19 rather than beside `script`.
		Engine::scripthost
)

# Staged rather than referenced in place: a program started from anywhere finds
# them, and `--assets` moves them with everything else. The staged tree has the
# folders of the source tree: `examples/<demo>/<demo>.luau`, its camera companion,
# pipelines and world beside it, and its modules in `examples/<demo>/libraries`.
set(demos_root "${CMAKE_SOURCE_DIR}/builtin_demos")
set(demos_stage "${MONO_STAGE_ROOT}/assets/examples")
set(staged_demos)

macro(stage_demo_file source relative)
	set(staged "${demos_stage}/${relative}")
	get_filename_component(staged_directory "${staged}" DIRECTORY)
	add_custom_command(
		OUTPUT "${staged}"
		COMMAND ${CMAKE_COMMAND} -E make_directory "${staged_directory}"
		COMMAND ${CMAKE_COMMAND} -E copy_if_different "${source}" "${staged}"
		DEPENDS "${source}"
		COMMENT "Staging demo file ${relative}"
		VERBATIM)
	list(APPEND staged_demos "${staged}")
	mono_bundle_file("${source}" "examples/${relative}")
endmacro()

file(GLOB demo_files CONFIGURE_DEPENDS RELATIVE "${demos_root}"
	"${demos_root}/*/*.luau"
	"${demos_root}/*/*.js"
	"${demos_root}/*/*.aworld"
	"${demos_root}/*/*.pipeline")
foreach(file IN LISTS demo_files)
	# JavaScript is only here to show the same demo in both languages.
	string(REGEX REPLACE "\\.js$" ".luau" twin "${file}")
	if(NOT EXISTS "${demos_root}/${twin}")
		message(FATAL_ERROR "examples: builtin_demos/${file} has no Luau twin beside it")
	endif()
	stage_demo_file("${demos_root}/${file}" "${file}")
endforeach()

# **Recursive, and the tree shape is the point.** `script::MountModuleTree`
# mirrors a directory into `ModuleScript` instances following Rojo's rule, so
# `MagicCore/Presets/init.luau` has to still be inside `Presets` when it lands.
file(GLOB_RECURSE demo_modules CONFIGURE_DEPENDS RELATIVE "${demos_root}"
	"${demos_root}/*/libraries/*.luau")
list(FILTER demo_modules INCLUDE REGEX "^[^/]+/libraries/")
list(FILTER demo_modules EXCLUDE REGEX "^shared/")
foreach(file IN LISTS demo_modules)
	stage_demo_file("${demos_root}/${file}" "${file}")
endforeach()

# Modules more than one demo uses: one copy in the repository, in
# `builtin_demos/shared/libraries`, and a copy for each demo in the stage. A
# demo's modules hang under that demo's `Script`, so a world that never opens
# `Magic.luau` has no trace of `MagicCore` in it. `<demo>/<library>`, one a line.
set(shared_libraries
	BlackHoleSimulator/DemoSet
	BlackHoleSimulator/DemoTour
	BlackHoleSimulator/HoleLight
	BouncedLight/DemoPanel
	BouncedLight/DemoSet
	BouncedLight/DemoViews
	Fireworks/WildWalk
	FloatingIslands/DemoViews
	FloatingIslands/WildSky
	FloatingIslands/WildSound
	FloatingIslands/WildWalk
	FloatingIslands/Wildwood
	Orrery/HoleLight
	Rings/DemoSet
	Rings/DemoTour
	WormholeLight/DemoSet
	WormholeLight/DemoTour
	Island/DemoViews
	LightScattering/DemoViews
	Oasis/DemoSet
	Oasis/DemoViews
	Lighting/DemoPanel
	Tornado/DemoBoard
	Tornado/DemoPanel
	Weather/DemoBoard
	Weather/DemoPanel
	Tornado/StormKit
	Weather/StormKit
	Magic/DemoSet
	Magic/DemoTour
	Magic/MagicCore
	Magic/TerrainCore
	Magic/TerrainRuntime
	MagicTests/MagicCore
	MagicTests/TerrainCore
	MagicTests/TerrainRuntime
	Materials/DemoSet
	Materials/DemoTour
	Mirrors-1-world/DemoSet
	Mirrors-1-world/DemoTour
	Mirrors-1-world/MirrorFacets
	Particles/DemoSet
	Particles/DemoTour
	Planet/ReefForms
	Planet/ReefKit
	Planet/StormKit
	RecursionHall/DemoSet
	RecursionHall/DemoTour
	Reef/ReefForms
	Reef/ReefKit
	StressMirrors/MirrorFacets
	StressParticles/DemoSet
	StressParticles/DemoTour
	SurvivalIsles/DemoBoard
	SurvivalIsles/DemoPanel
	SurvivalIsles/GroundCover
	SurvivalIsles/WildScout
	SurvivalIsles/WildSky
	SurvivalIsles/WildSound
	SurvivalIsles/WildWalk
	SurvivalIsles/Wildwood
	Tunnels/DemoSet
	Tunnels/DemoTour
	WaterShapes/DemoViews
	WildForest/DemoViews
	WildForest/GroundCover
	WildForest/WildScout
	WildForest/WildSky
	WildForest/WildSound
	WildForest/WildWalk
	WildForest/Wildwood
	WildSoundTests/WildSound)
foreach(pair IN LISTS shared_libraries)
	string(REGEX MATCH "^([^/]+)/(.+)$" pair "${pair}")
	set(demo_name "${CMAKE_MATCH_1}")
	set(library_name "${CMAKE_MATCH_2}")
	file(GLOB_RECURSE library_files CONFIGURE_DEPENDS RELATIVE "${demos_root}/shared/libraries"
		"${demos_root}/shared/libraries/${library_name}/*.luau")
	if(NOT library_files)
		message(FATAL_ERROR "examples: ${demo_name} names ${library_name}, which is not in builtin_demos/shared/libraries")
	endif()
	foreach(file IN LISTS library_files)
		stage_demo_file("${demos_root}/shared/libraries/${file}" "${demo_name}/libraries/${file}")
	endforeach()
endforeach()

# The tests of a library that belongs to one demo borrow it from there.
# `<test scene>/<demo>/<library>`, one a line.
set(borrowed_libraries
	IsleKitTests/SurvivalIsles/IsleKit)
foreach(line IN LISTS borrowed_libraries)
	string(REGEX MATCH "^([^/]+)/([^/]+)/(.+)$" line "${line}")
	set(test_name "${CMAKE_MATCH_1}")
	set(library_root "${demos_root}/${CMAKE_MATCH_2}/libraries")
	set(library_name "${CMAKE_MATCH_3}")
	file(GLOB_RECURSE library_files CONFIGURE_DEPENDS RELATIVE "${library_root}" "${library_root}/${library_name}/*.luau")
	if(NOT library_files)
		message(FATAL_ERROR "examples: ${test_name} borrows ${library_name}, which is not in ${library_root}")
	endif()
	foreach(file IN LISTS library_files)
		stage_demo_file("${library_root}/${file}" "${test_name}/libraries/${file}")
	endforeach()
endforeach()

# A staged file with no source goes, so a pruned demo stops being listed, loaded
# and captured. Runs at configure time, which the CONFIGURE_DEPENDS globs above
# trigger on a removal.
file(GLOB_RECURSE stale_demos "${demos_stage}/*")
if(stale_demos)
	list(REMOVE_ITEM stale_demos ${staged_demos})
endif()
if(stale_demos)
	file(REMOVE ${stale_demos})
endif()

# What the built-in demos show and the engine itself does not need. The cache is
# outside the build tree, so every preset shares one cook.
# A browser build packs what a native build cooked: `assetc` does not run in a page.
if(EMSCRIPTEN)
	add_custom_target(example_scenes ALL DEPENDS ${staged_demos})
	add_dependencies(engine_examples example_scenes)
	return()
endif()
include("${CMAKE_SOURCE_DIR}/mono.build/DemoAssets.cmake")
mono_stage_demo_assets(demo_assets_stamp
	SOURCE "${demos_root}"
	STAGE "${MONO_STAGE_ROOT}/assets"
	WORK "${CMAKE_BINARY_DIR}/demoassets"
	CACHE "${CMAKE_SOURCE_DIR}/.cache/assetc")

set_property(GLOBAL PROPERTY MONO_BUNDLE_DEMO_STAMP "${demo_assets_stamp}")

add_custom_target(example_scenes ALL DEPENDS ${staged_demos} "${demo_assets_stamp}")
add_dependencies(engine_examples example_scenes)
