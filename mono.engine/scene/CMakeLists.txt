# L7. What a thing in a world *is* - the component set both programs share.
#
# The ECS is storage and must not know what a Transform is; a program owning its
# own Transform is two definitions of one fact, which is the debt this module
# exists to pay off. So the components live one layer above the storage and
# below everything that reads them.
#
# `shared`, and that is the load-bearing half. A server-tier host writes a
# `DrawInstance` and a client-tier consumer reads it, so the payload cannot be
# either tier - see AGENTS.md on why no device type may appear here.
#
# One private vendor, zstd, which packs the pixels and arrays an EditableImage
# or EditableMesh saves as text (`src/editable/SavedBlob.cpp`). It reaches no
# public header. glm reaches the resolved camera matrices through
# `Engine::core`, which already propagates it for `CFrame`.
#
# `spatial` is here for one type. `Collider` carries the layer it is on and the
# set it collides with, and those are the same two numbers a query takes - so
# they are `spatial::LayerMask` on both sides rather than a `uint32_t` here and
# a named type there. L6 is below L7, so the edge goes downward; it buys nothing
# else and must not start to.
#
# `collision` is here for `CollisionShapes`, which is the table a
# `Collider::Geometry` name resolves through. L5 is below L7, so the edge goes
# downward, and it is the shortest way geometry can reach a component: the
# alternative would be `physics` at L8 owning the table, which would put a
# `server`-tier host that merely wants to *fill* it at L8 too. It buys nothing
# else - no file reading, no hull building at load time - and must not start to.
#
# `wormhole` (L2) is here for its parameter sanitiser and nothing else.
#
# Deliberately does not depend on physics, assets or render. AGENTS.md in this
# directory gives the reasons.
mono_add_library(scene
	TIER shared
	DEPS
		Engine::core
		Engine::collision
		Engine::ecs
		Engine::parallel
		Engine::spatial
		# L2, for `wormhole::Sanitized`: the one place a mouth's valid ranges
		# live, so the snapshot every reader takes is already clamped.
		Engine::wormhole
		# L4, for the streaming grid, cell states and demand order that the
		# authored cell rows are read into.
		Engine::world
	VENDOR
		Vendor::zstd
)

# Each machine works the island and its rivers out for itself and must get the same bits,
# so no product may be fused with a sum. See the top of each file.
set(same_bits "${CMAKE_CURRENT_SOURCE_DIR}/src/terrain/GroundBounds.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/terrain/GrownCorners.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/terrain/IslandGround.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/terrain/IsleMap.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/terrain/IslesGround.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/terrain/RiverNetwork.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/terrain/RoundGround.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/terrain/TerrainWorks.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/FarWoods.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/PlanetBiomes.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/PlanetFaces.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/PlanetGround.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/bake/Climate.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/bake/PlanetBake.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/bake/Plates.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/bake/Rain.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/bake/Shape.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/PlanetMap.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/PlanetRivers.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/PlanetWait.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/PlanetWeather.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/planets/Planets.cpp")
if(MSVC)
	set_source_files_properties(${same_bits} PROPERTIES COMPILE_OPTIONS "/fp:precise")
else()
	set_source_files_properties(${same_bits} PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

# The surface shaders the engine ships, embedded because a headless server reads
# their parameters too. See `content/StockShaders.hpp`.
set(stock_shader_dir "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(stock_shaders "${CMAKE_CURRENT_BINARY_DIR}/StockShaderFiles.cpp")
file(GLOB stock_shader_files RELATIVE "${stock_shader_dir}" CONFIGURE_DEPENDS "${stock_shader_dir}/*.glsl")
list(SORT stock_shader_files)
list(JOIN stock_shader_files "|" stock_shader_entries)
list(TRANSFORM stock_shader_files PREPEND "${stock_shader_dir}/" OUTPUT_VARIABLE stock_shader_inputs)
add_custom_command(
	OUTPUT "${stock_shaders}"
	COMMAND "${CMAKE_COMMAND}"
		"-DSOURCE_DIR=${stock_shader_dir}"
		"-DOUTPUT=${stock_shaders}"
		"-DHEADER=engine/scene/content/StockShaders.hpp"
		"-DNAMESPACE=engine::scene"
		"-DFUNCTION=StockShaderFiles"
		"-DROW=StockShaderFile"
		"-DFILES=${stock_shader_entries}"
		-P "${CMAKE_SOURCE_DIR}/mono.build/EmbedScripts.cmake"
	DEPENDS ${stock_shader_inputs} "${CMAKE_SOURCE_DIR}/mono.build/EmbedScripts.cmake"
	COMMENT "Embedding the engine's surface shaders"
	VERBATIM
)
target_sources(engine_scene PRIVATE "${stock_shaders}")

if(MONO_FUZZ_SCENE)
	mono_add_fuzzer(fuzz_material_graph
		SOURCES fuzz/MaterialGraph.cpp
		INSTRUMENT engine_core engine_scene
	)
	mono_add_fuzzer(fuzz_planet_map
		SOURCES fuzz/PlanetMap.cpp
		INSTRUMENT engine_core engine_scene
	)
	target_include_directories(fuzz_planet_map PRIVATE src)
	mono_add_fuzzer(fuzz_terrain_edits
		SOURCES fuzz/TerrainEdits.cpp
		INSTRUMENT engine_core engine_scene
	)
	target_include_directories(fuzz_terrain_edits PRIVATE src)
endif()

option(MONO_FUZZ_SURFACE_MASKS "Build the painted mask reader with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_SURFACE_MASKS)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_SURFACE_MASKS requires Clang with libFuzzer")
	endif()
	# Keep archive extraction separate from the instrumented reader.
	set_target_properties(engine_scene PROPERTIES UNITY_BUILD OFF)
	add_executable(fuzz_surface_masks
		fuzz/SurfaceMasks.cpp src/SurfaceMaskCodec.cpp src/SurfaceMaskGrid.cpp)
	target_include_directories(fuzz_surface_masks PRIVATE include src)
	target_link_libraries(fuzz_surface_masks PRIVATE Engine::scene)
	target_compile_options(fuzz_surface_masks PRIVATE
		-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
	target_link_options(fuzz_surface_masks PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_surface_masks PROPERTIES
		UNITY_BUILD OFF RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()
