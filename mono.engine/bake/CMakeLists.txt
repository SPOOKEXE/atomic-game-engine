# L9. Turning somebody else's file into one of ours.
#
# grug keep publishing formats here: model files, BMP, GIF, SVG and Roblox.
# PNG/JPEG pixels come from bounded L8 imagecodec, also used by runtime image
# buffers under the user-approved decoder exception. assets owns cooked bytes.
# Shipped programs still cannot link bake; script only links imagecodec.
# expected_graph.json checks that separation.
#
# `shared` rather than a tool-tier idea because two things bake: the `assetc`
# CLI and the studio's import. A second copy of a glTF reader is how a format
# acquires a dialect, which is the same argument `assets` makes about the
# manifest.
#
# grug vendors stay private. JSON parses glTF and zstd inflates Roblox chunks.
# imagecodec owns PNG CRC and DEFLATE. no vendor type reaches these public headers.
#
# **The `.rbxm` reader inflates two framings and vendors one of them**, which is
# a line worth having in the file that declares the dependency: an LZ4 block is
# a hundred lines with no framing, no checksum and no dictionary, and a submodule
# for it would be larger than the decompressor. A Zstandard frame is entropy
# coding and a real library, and `delivery` already links this one.
mono_add_library(bake
	TIER shared
	DEPS
		Engine::core
		# Pure authored-sweep topology for Graph::Run. Payload checks stay here.
		Engine::graphcore
		Engine::assets
		Engine::imagecodec
		# Shared deterministic geometry also feeds live regional previews.
		Engine::procedural

		# L9, `shared`. The node vocabulary and the document format, split out at
		# v0.13 so that `Engine::game` can read a pipeline without linking the
		# decoders below. `D00102`, and `bakegraph/CMakeLists.txt` carries the
		# argument. What is left here is everything that touches a payload.
		Engine::bakegraph

		# Checked 2D image evaluation stays separate from foreign source decoders.
		Engine::imagegraph

		# L2, `shared`. A large Roblox place converts its subtrees on the job pool.
		Engine::parallel
	VENDOR
		Vendor::json
		# FBX arrays and older `.blend` files are DEFLATE streams.
		Vendor::miniz
		Vendor::roblox_files
		Vendor::zstd
)

if(TARGET test_bake)
	# The suites write compressed `.blend` and FBX files to read back.
	target_link_libraries(test_bake PRIVATE Vendor::miniz Vendor::zstd)
endif()

option(MONO_FUZZ_BAKE "Build hostile bake importers with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_BAKE)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_BAKE requires Clang with libFuzzer")
	endif()

	# Compile the importer into this standalone target so libFuzzer instruments
	# its parser. This creates no dependency from a shipped runtime module to bake.
	set(bake_fuzz_options -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
	add_executable(fuzz_bake_svg fuzz/Svg.cpp src/Svg.cpp)
	target_include_directories(fuzz_bake_svg PRIVATE src)
	target_link_libraries(fuzz_bake_svg PRIVATE Engine::core Engine::assets)
	target_compile_options(fuzz_bake_svg PRIVATE ${bake_fuzz_options})
	target_link_options(fuzz_bake_svg PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_bake_svg PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")

	# FBX, Blender and Photoshop files, through the registry. The seeds come from
	# the builders the suites read back.
	set_target_properties(engine_bake PROPERTIES UNITY_BUILD OFF)
	add_executable(fuzz_bake_importers fuzz/Importers.cpp src/Blend.cpp src/BlendFile.cpp
		src/Fbx.cpp src/FbxFile.cpp src/Importer.cpp src/Psd.cpp src/SceneBuilder.cpp)
	target_include_directories(fuzz_bake_importers PRIVATE src tests)
	target_link_libraries(fuzz_bake_importers PRIVATE Engine::bake Vendor::miniz Vendor::zstd)
	target_compile_options(fuzz_bake_importers PRIVATE
		${bake_fuzz_options} -fno-sanitize-recover=undefined)
	target_link_options(fuzz_bake_importers PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_bake_importers PROPERTIES
		UNITY_BUILD OFF RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()
