# L8. What a game is made of, as far as the bytes are concerned.
#
# Content addressing, chunking, the hash tree and the manifest - the format both
# halves of content delivery share. The running game uses these to fetch and
# verify; `mono.cdn` uses the same functions to build, sign and serve. Writing
# the format twice is how a format acquires a dialect, and the bug that produces
# is a client rejecting content the origin considers valid.
#
# **This module deliberately does not depend on `scene`.** That is the whole
# reason the content origin can link it alone and remain a program with no
# simulation in it.
#
# Every vendor is VENDOR rather than VENDOR_PUBLIC, so neither `blake3.h` nor
# any Crypto++ header reaches a public header and no consumer of this module
# inherits one. `ContentHash`, `PublicKey` and `SignatureBytes` are plain byte
# arrays of our own and say nothing about what produced them.
#
# Crypto++ supplies Ed25519 - through its flat `Donna` API rather than the
# PK_Signer machinery, because one signature per published manifest needs none
# of that - and the constant-time compare. BLAKE3 supplies the content hash.
mono_add_library(assets
	TIER shared
	DEPS
		Engine::core
		# The work log reads a thread's processor time and the process's memory.
		Engine::parallel
		# Cooked placement records share exact coordinates and stable domain names.
		Engine::procedural
	VENDOR
		Vendor::blake3
		Vendor::cryptopp
		# The archives inside a program that ships as one file.
		Vendor::miniz
)
if(TARGET test_assets)
	# The suite writes such an archive.
	target_link_libraries(test_assets PRIVATE Vendor::miniz)
endif()

option(MONO_FUZZ_SHADER "Build the cooked shader parser with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_SHADER)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_SHADER requires Clang with libFuzzer")
	endif()
	# Compile the actual parser and hashing boundary with coverage and sanitizers.
	# Linking the ordinary assets archive alone would leave the parser uninstrumented.
	add_executable(fuzz_shader fuzz/Shader.cpp src/Shader.cpp src/ContentHash.cpp)
	target_include_directories(fuzz_shader PRIVATE include)
	target_link_libraries(fuzz_shader PRIVATE Engine::core Vendor::blake3)
	target_compile_options(fuzz_shader PRIVATE
		-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
	target_link_options(fuzz_shader PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_shader PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()

option(MONO_FUZZ_PROCEDURAL_DESCRIPTION "Build the PRD1 parser with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_PROCEDURAL_DESCRIPTION)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_PROCEDURAL_DESCRIPTION requires Clang with libFuzzer")
	endif()
	# Instrument the actual decoder and byte/hash helpers, not only its caller.
	set_target_properties(engine_assets engine_core PROPERTIES UNITY_BUILD OFF)
	add_executable(fuzz_procedural_description
		fuzz/ProceduralDescription.cpp src/ProceduralDescription.cpp src/ContentHash.cpp
		../core/src/Bytes.cpp)
	target_include_directories(fuzz_procedural_description PRIVATE include)
	target_link_libraries(fuzz_procedural_description PRIVATE Engine::assets Vendor::blake3)
	target_compile_options(fuzz_procedural_description PRIVATE
		-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
	target_link_options(fuzz_procedural_description PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_procedural_description PROPERTIES
		UNITY_BUILD OFF RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()

option(MONO_FUZZ_CELL_BUNDLE "Build the streaming cell bundle parser with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_CELL_BUNDLE)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_CELL_BUNDLE requires Clang with libFuzzer")
	endif()
	# Instrument the parser and the byte and hash helpers under it.
	add_executable(fuzz_cell_bundle
		fuzz/CellBundle.cpp src/CellBundle.cpp src/ContentHash.cpp ../core/src/Bytes.cpp)
	target_include_directories(fuzz_cell_bundle PRIVATE include)
	target_link_libraries(fuzz_cell_bundle PRIVATE Engine::core Vendor::blake3)
	target_compile_options(fuzz_cell_bundle PRIVATE
		-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g)
	target_link_options(fuzz_cell_bundle PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_cell_bundle PROPERTIES
		UNITY_BUILD OFF RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()

option(MONO_FUZZ_ASSETS "Build the clip, pose, mesh and texture readers with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_ASSETS)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "MONO_FUZZ_ASSETS requires Clang with libFuzzer")
	endif()
	# Instrument the readers and the byte helpers under them.
	set_target_properties(engine_assets engine_core PROPERTIES UNITY_BUILD OFF)
	add_executable(fuzz_asset_formats
		fuzz/AssetFormats.cpp src/Animation.cpp src/AnimationPose.cpp src/CompressedAnimation.cpp
		src/Mesh.cpp src/MeshPacking.cpp src/PoseDatabase.cpp src/Texture.cpp src/TextureBlocks.cpp
		../core/src/Bytes.cpp)
	target_include_directories(fuzz_asset_formats PRIVATE include src)
	target_link_libraries(fuzz_asset_formats PRIVATE Engine::assets)
	target_compile_options(fuzz_asset_formats PRIVATE
		-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined
		-fno-omit-frame-pointer -O1 -g)
	target_link_options(fuzz_asset_formats PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(fuzz_asset_formats PROPERTIES
		UNITY_BUILD OFF RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endif()
