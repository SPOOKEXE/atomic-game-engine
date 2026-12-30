# L12 [client]. The GLSL this module binds lives in Engine::resources.

set(render_vendor SDL3::SDL3 shaderc SPIRV-Tools-opt Vendor::spirv-cross Vendor::zstd freetype)
if(APPLE)
	# SDL loads this dynamically. Naming it here lets mono_add_program stage it
	# for every executable that actually links the renderer.
	list(APPEND render_vendor MoltenVK::Runtime)
endif()

mono_add_library(render
	TIER client
	DEPS
		Engine::core
		Engine::parallel

		# Portal image adapters use copied presentation traffic and joined world jobs.
		Engine::world

		# WorldPresentation is the shared world-to-renderer boundary.
		Engine::ecs

		# Scene data and culling decisions are shared with headless hosts.
		Engine::graph

		# Authored buffer plans remain device-free below this GPU host.
		Engine::computegraph

		# The GPU adapter consumes the immutable bounded L9 image document and plan.
		Engine::imagegraph

		# Shared interface draw data; the client does not link Engine::ui.
		Engine::gui

		Engine::scene
		# Weather reference arithmetic and residency policy stay device-free at L8.
		Engine::weather

		# The surface drawn is the one bodies float on, so the renderer packs the
		# same compiled waves physics asked. L9, downward.
		Engine::water

		# `render::ParticleBatch` names the effects block, spawn state and runtime
		# rows. The renderer owns the particle pool and steps it, so those layouts
		# have to be the ones simulation writes. That makes it a public dependency
		# in the same way `assets` is - the payload
		# type has to propagate to whoever fills a batch.
		#
		# L8 is below L12 and `effects` is `shared`, so the edge goes downward and
		# the tier check has nothing to say about it.
		Engine::effects

		# The renderer copies an installed analytical storm into its presentation
		# packet for the GPU particle field. This is a downward L12 to L8 edge.
		Engine::physics

		Engine::script

		# Public table APIs use asset data types.
		Engine::assets

		# The built-in SPIR-V, and the one name that says where it is staged.
		#
		# **A link edge for files rather than for symbols, and it has to be one.**
		# `mono_add_program` stages the shaders of every module a program links,
		# so a renderer that read `shaders/resources/` without linking the module
		# that owns it would build, link, stage nothing and fail at pipeline
		# creation on a machine where a full build had not happened to run first.
		Engine::resources

		# SPIR-V to MSL, for the half a build step cannot do.
		#
		# **A module rather than a function in here, because there are two
		# callers.** `mono.tools/shadercross` translates the built-in shaders
		# during the build and this translates a `ShaderScript` while the engine
		# runs; one implementation is what stops the two from disagreeing about
		# which texture is `[[texture(0)]]`, which on macOS is a surface sampling
		# somebody else's map and on Linux is nothing at all.
		Engine::msl

		# The CPU wormhole reference: the lens table the sphere mouth uploads and
		# the shape constants the lens shader's march must agree with. L2, so the
		# edge goes downward.
		Engine::wormhole

	# Keep GPU and shader compiler types private to implementation files.
	VENDOR ${render_vendor}

	# Atlas headers only; no imgui library is linked.
	VENDOR_INCLUDES
		${CMAKE_SOURCE_DIR}/mono.vendor/imgui
		${CMAKE_SOURCE_DIR}/mono.vendor/sdl/src/video/khronos
)

# The text an authored surface is wrapped in, from the files the build compiles.
set(embedded_shader_dir "${CMAKE_SOURCE_DIR}/mono.engine/resources/shaders")
set(embedded_shaders "${CMAKE_CURRENT_BINARY_DIR}/EngineShaderSources.cpp")
file(GLOB embedded_shader_inputs CONFIGURE_DEPENDS "${embedded_shader_dir}/*.glsl" "${embedded_shader_dir}/*.vert"
	"${embedded_shader_dir}/particle.frag" "${embedded_shader_dir}/gpu-particle-field.frag"
	"${embedded_shader_dir}/environment-clouds.comp" "${embedded_shader_dir}/weather-reconstruct.comp"
	"${embedded_shader_dir}/particle-layer.frag" "${embedded_shader_dir}/weather-fallback.frag")
add_custom_command(
	OUTPUT "${embedded_shaders}"
	COMMAND "${CMAKE_COMMAND}"
		"-DSOURCE_DIR=${embedded_shader_dir}"
		"-DOUTPUT=${embedded_shaders}"
		"-DENTRIES=SURFACE_SHADING_GLSL=surface-shading.glsl,ENGINE_BRDF_GLSL=engine-brdf.glsl,ENGINE_SURFACE_GLSL=engine-surface.glsl,ENGINE_SURFACE_MAIN_GLSL=engine-surface-main.glsl,ENGINE_PASS_GLSL=engine-pass.glsl,ENGINE_RAIN_GLSL=engine-rain.glsl,ENGINE_WET_GLSL=engine-wet.glsl,ENGINE_RAINDROPS_GLSL=engine-raindrops.glsl,ENGINE_WRINKLE_GLSL=engine-wrinkle.glsl,ENGINE_LOOK_GLSL=engine-look.glsl,ENGINE_GROUND_GLSL=engine-ground.glsl,ENGINE_SCATTER_GLSL=engine-scatter.glsl,ENGINE_SHELL_GLSL=engine-shell.glsl,ENGINE_VERTEX_GLSL=engine-vertex.glsl,IMAGEGRAPH_KINDS_GLSL=imagegraph-kinds.glsl,OPAQUE_VERTEX_GLSL=opaque.vert,PACKED_OPAQUE_VERTEX_GLSL=packed-opaque.vert,SHADOW_VERTEX_GLSL=shadow.vert,PACKED_SHADOW_VERTEX_GLSL=packed-shadow.vert,VELOCITY_VERTEX_GLSL=velocity.vert,PACKED_VELOCITY_VERTEX_GLSL=packed-velocity.vert,PARTICLE_FRAG=particle.frag,GPU_PARTICLE_FIELD_FRAG=gpu-particle-field.frag,ENVIRONMENT_CLOUDS_COMP=environment-clouds.comp,WEATHER_RECONSTRUCT_COMP=weather-reconstruct.comp,PARTICLE_LAYER_FRAG=particle-layer.frag,WEATHER_FALLBACK_FRAG=weather-fallback.frag"
		-P "${CMAKE_SOURCE_DIR}/mono.build/EmbedShaders.cmake"
	DEPENDS ${embedded_shader_inputs} "${CMAKE_SOURCE_DIR}/mono.build/EmbedShaders.cmake"
	COMMENT "Embedding authored surface GLSL"
	VERBATIM
)
if(TARGET engine_render)
	target_sources(engine_render PRIVATE "${embedded_shaders}")
endif()

# Trees and poses for rays are worked out four floats at a time and are the same to the
# byte as a plain loop. Compilers for targets with an FMA fuse `a * b + c` by default and
# would round the two differently.
if(NOT MSVC)
	set(ray_sources src/raytrace/Bvh.cpp src/raytrace/RayMesh.cpp tests/raytrace/BvhBuild.cpp
		benchmarks/RayBuild.cpp)
	list(TRANSFORM ray_sources PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
	set_source_files_properties(${ray_sources} PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

foreach(queue_target engine_render test_render bench_render)
	if(TARGET ${queue_target})
		target_include_directories(${queue_target} PRIVATE
			${CMAKE_SOURCE_DIR}/mono.build/private
			${CMAKE_SOURCE_DIR}/mono.vendor/sdl/src/video/khronos
		)
	endif()
endforeach()

# NVIDIA's DLSS SDK is theirs and stays out of this repository: name a copy of
# github.com/NVIDIA/DLSS to build with it. Only their loader is linked. The library with the
# network is found when the program runs, and whoever ships it beside a program has their
# licence to keep.
set(MONO_DLSS_SDK "" CACHE PATH "A copy of NVIDIA's DLSS SDK, to build the dlss upscaler")
if(MONO_DLSS_SDK AND TARGET engine_render)
	if(NOT MONO_SDL_VULKAN_QUEUES)
		message(FATAL_ERROR "MONO_DLSS_SDK needs MONO_SDL_VULKAN_QUEUES, which hands it the device.")
	endif()
	if(WIN32)
		set(dlss_libraries "${MONO_DLSS_SDK}/lib/Windows_x86_64/rel")
		set(dlss_loader "${MONO_DLSS_SDK}/lib/Windows_x86_64/x64/nvsdk_ngx_d$<$<CONFIG:Debug>:_dbg>.lib")
		set(dlss_found "${MONO_DLSS_SDK}/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib")
	elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
		set(dlss_libraries "${MONO_DLSS_SDK}/lib/Linux_x86_64/rel")
		set(dlss_loader "${MONO_DLSS_SDK}/lib/Linux_x86_64/libnvsdk_ngx.a")
		set(dlss_found "${dlss_loader}")
	else()
		message(FATAL_ERROR "NVIDIA has no DLSS for this system. Leave MONO_DLSS_SDK empty.")
	endif()
	if(NOT EXISTS "${dlss_found}" OR NOT EXISTS "${MONO_DLSS_SDK}/include/nvsdk_ngx_vk.h")
		message(FATAL_ERROR "MONO_DLSS_SDK is no copy of the DLSS SDK: ${MONO_DLSS_SDK}")
	endif()
	set_source_files_properties(src/upscale/Dlss.cpp PROPERTIES
		COMPILE_DEFINITIONS "MONO_DLSS_SDK_LIBRARIES=\"${dlss_libraries}\"")
	target_include_directories(engine_render SYSTEM PRIVATE "${MONO_DLSS_SDK}/include")
	target_link_libraries(engine_render PRIVATE "${dlss_loader}" ${CMAKE_DL_LIBS})
endif()

# On a 32-bit target Vulkan's handles are integers unless asked otherwise, and the
# diagnostics keep them as pointers. A page has no Vulkan, so no driver reads them.
if(EMSCRIPTEN)
	target_compile_definitions(engine_render PRIVATE VK_USE_64_BIT_PTR_DEFINES=1)
endif()

# Compile the extension example as part of the render suite. It stays out of
# the shipped library while every API call in it remains build-checked.
if(TARGET test_render)
	target_sources(test_render PRIVATE examples/CustomNode.cpp)
	target_include_directories(test_render PRIVATE examples)
	# Headless GPU cases exercise the private backend boundary with real SDL
	# resources. The render library keeps SDL private for all public consumers;
	# its own suite is the one deliberate backend-aware caller.
	target_link_libraries(test_render PRIVATE SDL3::SDL3)
	# Portal camera images run actual character movement and obstruction queries.
	target_link_libraries(test_render PRIVATE Engine::physics)
	# Device cloth is checked against the CPU solver it stands in for.
	target_link_libraries(test_render PRIVATE Engine::deform)
	# The SkyGrid benchmark test loads its authored Luau scene and compiles every
	# selected ShaderScript through ShaderLibrary. This is test-only: the renderer
	# does not need example content to ship.
	target_link_libraries(test_render PRIVATE Engine::examples)
	# Crowns are measured on plants the engine grows.
	target_link_libraries(test_render PRIVATE Engine::vegetation)
	# Typed compute bridge cases run both installed script VMs on the real device.
	target_link_libraries(test_render PRIVATE Engine::scripthost)
endif()

# The atlas experiment owns a real headless SDL device. Benchmarks normally
# measure renderer CPU preparation only, so keep this backend dependency on the
# one opt-in GPU suite rather than widening the render library's public API.
set(MONO_NSIGHT_SDK_ROOT "" CACHE PATH "Optional Nsight Graphics SDK for opt-in benchmark capture")
if(TARGET bench_render)
	target_link_libraries(bench_render PRIVATE SDL3::SDL3 Engine::scripthost Engine::deform)
	# C01 executes the shipped BufferCompute scripts from the staged asset tree.
	add_dependencies(bench_render example_scenes)
	if(MONO_NSIGHT_SDK_ROOT)
		find_path(MONO_NSIGHT_SDK_INCLUDE NGFX_GPUTrace_Vulkan.h
			HINTS "${MONO_NSIGHT_SDK_ROOT}/include" "${MONO_NSIGHT_SDK_ROOT}"
			NO_DEFAULT_PATH REQUIRED
		)
		target_include_directories(bench_render SYSTEM PRIVATE "${MONO_NSIGHT_SDK_INCLUDE}")
		target_compile_definitions(bench_render PRIVATE MONO_NGFX_SDK=1)
		target_link_libraries(bench_render PRIVATE ${CMAKE_DL_LIBS})
	endif()
endif()

option(MONO_FUZZ_PORTAL_EXCHANGE "Build portal image codecs with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_PORTAL_EXCHANGE)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_PORTAL_EXCHANGE requires Clang with libFuzzer")
	endif()
	# Instrument the codec itself, including nested geometry validation.
	add_executable(fuzz_portal_exchange fuzz/PortalExchange.cpp src/portal/PortalExchange.cpp src/portal/PortalGeometry.cpp)
	target_include_directories(fuzz_portal_exchange PRIVATE include)
	target_link_libraries(fuzz_portal_exchange PRIVATE Engine::core Engine::assets Vendor::zstd)
	target_compile_options(fuzz_portal_exchange PRIVATE
		-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
	target_link_options(fuzz_portal_exchange PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_portal_exchange PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()

if(MONO_FUZZ_SCENE)
	# The admission sources are compiled in: instrumenting the whole renderer for
	# four files would take as long as building it again.
	mono_add_fuzzer(fuzz_baked_programs
		SOURCES fuzz/BakedPrograms.cpp src/resources/ShaderBake.cpp src/resources/ShaderAdmission.cpp
			src/resources/MaterialSamplerAdmission.cpp src/resources/ShaderCompiler.cpp
		INSTRUMENT engine_core engine_assets
		LINK Engine::render ${render_vendor}
	)
	target_include_directories(fuzz_baked_programs PRIVATE include src
		${CMAKE_SOURCE_DIR}/mono.vendor/sdl/src/video/khronos)
endif()
