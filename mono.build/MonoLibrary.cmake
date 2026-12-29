# MonoLibrary.cmake - module and program declarations, and the tier check.
#
# Every engine library is declared with mono_add_library and carries exactly one
# tier. Every program is declared with mono_add_program and stages into its own
# runnable directory. The tier rule is checked here, at configure time, so that a
# violation fails the build with the offending edge named rather than becoming a
# convention somebody has to remember.
#
# See docs/CODE_ARCH.md for the shape of a module (§3), the tiers (§5) and what
# each program links (§7).

include_guard(GLOBAL)

set(MONO_LIBRARY_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(MONO_KNOWN_TIERS shared client server)

# What each tier is allowed to link. One table, so the rule reads in one place.
set(MONO_TIER_ALLOWS_shared shared)
set(MONO_TIER_ALLOWS_client shared client)
set(MONO_TIER_ALLOWS_server shared server)

# Every module and program declared, in declaration order. The architecture test
# compares this against mono.tools/architecture/expected_graph.json.
set_property(GLOBAL PROPERTY MONO_ALL_MODULES "")
set_property(GLOBAL PROPERTY MONO_ALL_PROGRAMS "")

# ---------------------------------------------------------------------------
# Tier checking
# ---------------------------------------------------------------------------

# Vendor targets carry no tier. Absence means "not ours", not "shared" - a
# missing tier on a first-party target is caught by mono_add_library instead.
function(_mono_tier_of target out)
	set(tier "")
	if(TARGET ${target})
		get_target_property(tier ${target} MONO_TIER)
		if(tier STREQUAL "tier-NOTFOUND")
			set(tier "")
		endif()
	endif()
	set(${out} "${tier}" PARENT_SCOPE)
endfunction()

function(_mono_check_tiers target tier deps escapes)
	foreach(dep IN LISTS deps)
		_mono_tier_of("${dep}" dep_tier)
		if(dep_tier STREQUAL "")
			continue()
		endif()

		list(FIND MONO_TIER_ALLOWS_${tier} "${dep_tier}" allowed)
		if(allowed GREATER_EQUAL 0)
			continue()
		endif()

		list(FIND escapes "${dep}" excused)
		if(excused GREATER_EQUAL 0)
			message(STATUS "  tier escape: ${target} [${tier}] -> ${dep} [${dep_tier}]")
			continue()
		endif()

		message(FATAL_ERROR
			"Tier violation: ${target} is [${tier}] and may not depend on "
			"${dep}, which is [${dep_tier}].\n"
			"  A [${tier}] target may only link: ${MONO_TIER_ALLOWS_${tier}}\n"
			"  If this edge is deliberate, name it in ALLOW_TIER_ESCAPE and say "
			"why in a comment beside it."
		)
	endforeach()
endfunction()

# ---------------------------------------------------------------------------
# Shaders
# ---------------------------------------------------------------------------

# A module owning GLSL compiles it into a directory named after the module, so
# two modules cannot collide on fullscreen.vert. Programs copy those directories
# in wholesale, which is why the module name is part of the path.
# A constant a shader shares with C++ is passed in rather than typed twice.
#
# `defines` is a list of `NAME=VALUE`, each becoming a `-D` on the glslc command
# line. It exists because a number spelled in a header *and* in GLSL is a
# constraint the build does not check, which AGENTS.md rule 6 calls
# documentation - and the failure it hides is quiet in both directions: a shader
# capped lower silently ignores the tail of a uniform array, and one capped
# higher reads past the buffer. Both look like "that light does not work".
#
# The value is read out of the header that declares it, so C++ stays the one
# home and the shader carries no literal of its own to disagree with. A shader
# still compiles standalone, because each `#ifndef`s its own fallback.
function(_mono_add_shaders name target defines)
	set(source_dir "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
	if(NOT IS_DIRECTORY "${source_dir}")
		return()
	endif()

	file(GLOB_RECURSE sources CONFIGURE_DEPENDS
		"${source_dir}/*.vert" "${source_dir}/*.frag" "${source_dir}/*.comp")
	if(NOT sources)
		return()
	endif()

	# **`.glsl` is a shared fragment, not a stage, and it is compiled by nobody.**
	# `instance.glsl` holds the decode `opaque.vert` and `shadow.vert` both need;
	# a stage `#include`s it and glslc resolves the quoted path against the
	# including file's own directory.
	#
	# Every stage in the module depends on every one of them, which is coarser
	# than tracking real include edges. The cache avoids recompiling unchanged
	# inputs while retaining these dependencies, so a shared fragment edit cannot
	# leave a stale `.spv` that surfaces as a pipeline that will not create.
	file(GLOB_RECURSE shader_headers CONFIGURE_DEPENDS "${source_dir}/*.glsl" "${source_dir}/*.h")

	if(NOT MONO_GLSLC AND NOT EMSCRIPTEN)
		message(FATAL_ERROR
			"${name} owns shaders but no glslc was resolved.\n"
			"  A client-tier module was configured with MONO_BUILD_CLIENT off, "
			"or MONO_VENDORED_GLSLC is off and none is on PATH.")
	endif()

	set(stage "${MONO_SHADER_STAGE}/${name}")
	file(MAKE_DIRECTORY "${stage}")

	set(define_flags "")
	foreach(define IN LISTS defines)
		list(APPEND define_flags "-D${define}")
	endforeach()

	# A browser build has no compiler that runs here. It takes the words the native build made
	# of the same sources, and mono.browserclient packs them.
	set(compiled "${sources}")
	if(EMSCRIPTEN)
		set(compiled "")
	endif()

	set(outputs "")
	foreach(shader IN LISTS compiled)
		get_filename_component(shader_name "${shader}" NAME)
		set(spv "${stage}/${shader_name}.spv")
		get_source_file_property(shader_options "${shader}" MONO_GLSLC_OPTIONS)
		if(shader_options STREQUAL "NOTFOUND")
			set(shader_options "")
		endif()
		set(shader_flags ${define_flags} ${shader_options})
		add_custom_command(
			OUTPUT "${spv}"
			COMMAND "${CMAKE_COMMAND}"
				"-DMONO_SHADER_ROOT=${CMAKE_SOURCE_DIR}"
				"-DMONO_SHADER_CACHE=${MONO_SHADER_CACHE_DIR}"
				"-DMONO_SHADER_COMPILER=${MONO_GLSLC}"
				"-DMONO_SHADER_COMPILER_ID=${MONO_GLSLC_ID}"
				"-DMONO_SHADER_SOURCE=${shader}"
				"-DMONO_SHADER_OUTPUT=${spv}"
				"-DMONO_SHADER_INCLUDE=${source_dir}"
				"-DMONO_SHADER_FLAGS=${shader_flags}"
				"-DMONO_SHADER_HEADERS=${shader_headers}"
				-P "${MONO_LIBRARY_DIR}/ShaderCache.cmake"
			# The compiler is a dependency, not just a command. Without it a
			# shaderc bump leaves every .spv on disk stale, and the mismatch
			# surfaces as a pipeline that fails to create. The `.glsl` fragments
			# are dependencies for the same reason - see the glob above.
			DEPENDS "${shader}" ${shader_headers} ${MONO_GLSLC_DEPENDS}
				"${MONO_LIBRARY_DIR}/ShaderCache.cmake"
			COMMENT "SPIR-V ${name}/${shader_name}"
			VERBATIM
		)
		list(APPEND outputs "${spv}")

		# **MSL beside the SPIR-V, on every platform rather than on Apple.** The
		# translation is a property of the module and not of the machine doing
		# it, so translating only where the result is loaded would mean the one
		# platform that cannot run `just check` is the only one that ever
		# produces the file. Emitting it everywhere is what lets a Linux build
		# fail on a shader Metal could not express - which is the half of
		# `docs/DEFERRED.md` D00001 that does not need a Mac.
		#
		# The cost is one small process per shader; `just shader-check` reads
		# every one of these back, so nothing here is produced and unread.
		set(msl "${stage}/${shader_name}.msl")
		add_custom_command(
			OUTPUT "${msl}"
			COMMAND shadercross "${spv}" -o "${msl}"
			DEPENDS "${spv}" shadercross
			COMMENT "MSL ${name}/${shader_name}"
			VERBATIM
		)
		list(APPEND outputs "${msl}")
	endforeach()

	# Compiled for the check alone: a shader that glslc or Metal refuses fails the build of
	# every program that would have carried its source.
	add_custom_target(${target}_shaders DEPENDS ${outputs})

	# What a program reads is the source, and it compiles each shader the first time it needs
	# one. It has to compile what the build checked, so the defines and the shaders built with
	# the optimiser travel as `settings.txt`.
	set(readable "")
	set(settings "")
	foreach(file IN LISTS sources shader_headers)
		file(RELATIVE_PATH relative "${source_dir}" "${file}")
		list(APPEND readable "${relative}")
		get_source_file_property(shader_options "${file}" MONO_GLSLC_OPTIONS)
		if(shader_options MATCHES "-O")
			string(APPEND settings "optimise ${relative}\n")
		endif()
	endforeach()
	foreach(define IN LISTS defines)
		string(REPLACE "=" " " define "${define}")
		string(APPEND settings "define ${define}\n")
	endforeach()
	file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/shadersettings/${name}.txt" CONTENT "${settings}" @ONLY)
	set_property(TARGET ${target} PROPERTY MONO_SHADER_DIR "${source_dir}")
	set_property(TARGET ${target} PROPERTY MONO_SHADER_SOURCES "${readable}")
	set_property(TARGET ${target} PROPERTY MONO_SHADER_SETTINGS "${CMAKE_BINARY_DIR}/shadersettings/${name}.txt")
	set_property(TARGET ${target} PROPERTY MONO_SHADER_OUTPUTS "${outputs}")

	# **A module's staging directory is reconciled here, not merely written
	# to.** A `.spv` is an `add_custom_command` output and CMake deletes an
	# output only when the command that made it is re-run - so a shader that is
	# renamed, deleted, or moved to another module leaves its compiled form on
	# disk forever. `just shader-check` then reports on files whose source no
	# longer exists, which it did: 35 orphans from a v0.15 move sat beside 14
	# real ones and inflated the count to 49.
	#
	# Configure time is the right time because `CONFIGURE_DEPENDS` on the glob
	# above already re-runs the configure the moment the source set changes.
	set(expected "")
	foreach(output IN LISTS outputs)
		get_filename_component(output_name "${output}" NAME)
		list(APPEND expected "${output_name}")
	endforeach()
	_mono_prune_directory("${stage}" "${expected}")

	set_property(GLOBAL APPEND PROPERTY MONO_SHADER_MODULES "${name}")
endfunction()

# Copies one module's shader sources to `<stage>/shaders/<module>` and answers the copies.
#
# Every copy is a declared output, so a null build is null and a deleted file comes back.
# The compiled forms are inputs, so a source is staged only once it is known to compile.
# The folder is removed first, or a renamed shader would stay beside its replacement.
function(_mono_stage_shader_sources module_target stage out)
	get_target_property(name ${module_target} MONO_MODULE_NAME)
	get_target_property(dir ${module_target} MONO_SHADER_DIR)
	get_target_property(sources ${module_target} MONO_SHADER_SOURCES)
	get_target_property(settings ${module_target} MONO_SHADER_SETTINGS)
	get_target_property(compiled ${module_target} MONO_SHADER_OUTPUTS)
	set(folder "${stage}/shaders/${name}")
	set(staged ${sources} settings.txt)
	list(TRANSFORM staged PREPEND "${folder}/")
	list(TRANSFORM sources PREPEND "${dir}/")
	add_custom_command(
		OUTPUT ${staged}
		COMMAND ${CMAKE_COMMAND} -E rm -rf "${folder}"
		COMMAND ${CMAKE_COMMAND} -E copy_directory "${dir}" "${folder}"
		COMMAND ${CMAKE_COMMAND} -E copy "${settings}" "${folder}/settings.txt"
		DEPENDS ${sources} "${settings}" ${compiled}
		COMMENT "Staging shaders into ${folder}"
		VERBATIM)
	set(${out} "${staged}" PARENT_SCOPE)
endfunction()

# Everything in `directory` that is not named in `keep`, deleted.
#
# Not recursive and deliberately so: a shader stage is flat, and a sweep that
# descended would be one that could reach a directory somebody put there on
# purpose.
function(_mono_prune_directory directory keep)
	if(NOT IS_DIRECTORY "${directory}")
		return()
	endif()
	file(GLOB present RELATIVE "${directory}" "${directory}/*")
	foreach(entry IN LISTS present)
		if(NOT entry IN_LIST keep)
			file(REMOVE_RECURSE "${directory}/${entry}")
			message(STATUS "shaders: removed stale ${directory}/${entry}")
		endif()
	endforeach()
endfunction()

# The shader stage against the modules that still own shaders.
#
# **The other half of the reconciliation, and it is the half `_mono_add_shaders`
# structurally cannot do.** That function returns early for a module with no
# `shaders/` directory, so a module that *stops* owning shaders is a module
# nothing looks at again - which is exactly what happened when the built-in GLSL
# moved from `render` to `resources` and `shaderstage/render/` was left behind
# whole. Call this after every module has been declared.
function(mono_prune_shader_stage)
	if(NOT MONO_SHADER_STAGE)
		return()
	endif()
	get_property(owners GLOBAL PROPERTY MONO_SHADER_MODULES)
	_mono_prune_directory("${MONO_SHADER_STAGE}" "${owners}")
endfunction()

# ---------------------------------------------------------------------------
# Platform sources
# ---------------------------------------------------------------------------

# Anything under src/platform/<os>/ compiles only on that <os>. The alternative
# - one file per platform, each wrapped in an #if that empties it elsewhere -
# puts the same rule in every file and lets one of them forget.
#
# No public header names an operating system. This is the only place in the
# build that does.
if(WIN32)
	set(MONO_PLATFORM windows)
elseif(EMSCRIPTEN)
	set(MONO_PLATFORM web)
elseif(ANDROID)
	set(MONO_PLATFORM android)
elseif(IOS)
	set(MONO_PLATFORM ios)
elseif(APPLE)
	set(MONO_PLATFORM macos)
elseif(UNIX)
	set(MONO_PLATFORM linux)
else()
	message(FATAL_ERROR "Unknown platform. Add it to MONO_PLATFORM in MonoLibrary.cmake.")
endif()

set(MONO_ALL_PLATFORMS windows linux macos android ios web posix)

# `posix` is a family rather than a platform: everything except Windows. It
# exists so that an implementation genuinely shared by Linux, macOS, Android and
# iOS - process spawning, for one - is one file rather than four identical ones
# or one file wrapped in an #if that empties it four times.
#
# A specific platform directory still wins where the shared one is wrong; both
# would compile, so do not put two implementations of the same symbol in
# platform/posix/ and platform/linux/.
#
# A page is in the family too. Emscripten has the calls, and those a page cannot serve, such
# as starting a process, fail the way they fail on a machine that refuses them.
if(WIN32)
	set(MONO_PLATFORM_FAMILY windows)
else()
	set(MONO_PLATFORM_FAMILY posix)
endif()

function(_mono_select_platform_sources variable)
	set(kept "")
	foreach(source IN LISTS ${variable})
		set(excluded FALSE)
		foreach(platform IN LISTS MONO_ALL_PLATFORMS)
			if(platform STREQUAL MONO_PLATFORM OR platform STREQUAL MONO_PLATFORM_FAMILY)
				continue()
			endif()
			if(source MATCHES "/src/platform/${platform}/")
				set(excluded TRUE)
				break()
			endif()
		endforeach()
		if(NOT excluded)
			list(APPEND kept "${source}")
		endif()
	endforeach()
	# src/platform/web/A/B.cpp stands in for src/A/B.cpp and for src/platform/posix/A/B.cpp. A page lacks whole systems that every
	# other platform has, so a second folder of the common case would be the same file five times.
	if(MONO_PLATFORM STREQUAL "web")
		foreach(source IN LISTS kept)
			if(source MATCHES "^(.*/src)/platform/web/(.+)$")
				list(REMOVE_ITEM kept "${CMAKE_MATCH_1}/${CMAKE_MATCH_2}"
					"${CMAKE_MATCH_1}/platform/posix/${CMAKE_MATCH_2}")
			endif()
		endforeach()
	endif()
	set(${variable} "${kept}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# Paying for a header once instead of once per file
# ---------------------------------------------------------------------------

# The headers a precompiled header is worth building out of.
#
# The sixteen most-included standard headers across the first-party tree,
# counted rather than guessed - `<vector>` appears in 608 files, `<string>` in
# 441 - plus `pch/Catch2.hpp`, which only test targets can see. No engine
# headers, and that is the rule rather than an accident: a PCH holding an
# engine header would have to be rebuilt whenever that header changed, which is
# the case a developer waits through, and it could only be given to targets that
# link the module it came from. Adding
# `core/Log.hpp`, `core/Name.hpp` and the two hot value types to this list was
# measured at 14.7% against 14.0% for the list as it stands - a fifth of a
# percent for a coupling.
set(MONO_PCH_HEADERS
	"<algorithm>" "<array>" "<cmath>" "<cstddef>" "<cstdint>" "<cstring>"
	"<filesystem>" "<functional>" "<memory>" "<optional>" "<span>" "<string>"
	"<string_view>" "<unordered_map>" "<utility>" "<vector>"
	"${CMAKE_CURRENT_LIST_DIR}/pch/Catch2.hpp")

# What the shared .gch files hold on top of the list above (see
# mono_share_precompiled_headers). All of it is third-party or standard, because
# an edit to any header in a .gch recompiles every object that uses it.
set(MONO_SHARED_PCH_HEADERS
	"<atomic>" "<cassert>" "<charconv>" "<deque>" "<iomanip>" "<limits>" "<map>" "<numbers>"
	"<ostream>" "<set>" "<sstream>" "<stdexcept>" "<system_error>" "<unordered_set>" "<variant>"
	"<glm/gtc/matrix_transform.hpp>" "<glm/gtc/quaternion.hpp>")

# Whichever of the two header-amortising strategies this preset asked for.
#
# **They are two answers to one question and this repository picks one.** Both
# exist to stop the same header being parsed once per source file: a unity build
# concatenates eight sources so the headers are read once for the batch, and a
# precompiled header serialises the parse of the standard library so every
# source reads it back instead of re-parsing it. Applying both means paying to
# build a PCH per target that a unity build has already made almost redundant,
# so unity wins where a preset asks for it.
#
# Measured on this machine with the real compile flags, ccache bypassed, best of
# two runs each way, three modules of different shapes:
#
#   | module         | TUs | plain     | with PCH  |      |
#   |----------------|-----|-----------|-----------|------|
#   | `engine/net`   |  19 |  27.1 CPU |  22.7 CPU | -16% |
#   | `engine/scene` |  31 |  28.7 CPU |  24.7 CPU | -14% |
#   | `studio`       |  59 | 180.7 CPU | 164.6 CPU |  -9% |
#
# **10.4% weighted, which is why this ranks below the unity build rather than
# above it.** That is the opposite of the usual intuition about precompiled
# headers and it is the reason the number was taken rather than assumed;
# `docs/retired/ARCH_REVIEW.md` §E2 measured 11% independently, and the unity build
# measured 59% over the whole library set.
#
# **`unity_allowed` is FALSE for every test and benchmark binary, and that is a
# property of how a suite is declared rather than a shortcut.** `TEST_SUITE_ID`
# puts two fixed-name objects at file scope - `MonoTestSuiteId` and
# `MonoTestSuiteDeclaration` - and `TEST_DEPENDS` reads the first of them by
# that name. One file, one suite, one pair of objects. Concatenating eight test
# files puts eight of each in one translation unit, which is 509 redefinitions
# across the tree and not a thing renaming can fix: the contract the runner
# reads is that a suite *is* a file. Those binaries can take the precompiled
# header when enough sources share it. `release` builds no tests at all, so the
# preset this matters to is `ci`.
#
# One place for all three kinds, so that libraries, test binaries and benchmark
# binaries cannot end up on settings that disagree.
function(_mono_batch_headers target sources unity_allowed)
	list(LENGTH sources source_count)
	set(pch_min_sources 2)
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
		# GCC 13, full debug, no ccache: median clean CPU time for six 3-5 source
		# targets was 0.54-0.89 s lower without a PCH. Single-file incremental CPU
		# time was up to 0.20 s higher, across three interleaved samples each.
		# Six 6-8 source targets differed by at most 0.24 s clean CPU; without a
		# PCH, single-file incremental CPU was 0.08-0.20 s higher.
		# Skipping each PCH also saves about 77 MiB in the dev build.
		set(pch_min_sources 8)
	endif()
	if(MONO_UNITY_BUILD AND unity_allowed)
		set_target_properties(${target} PROPERTIES
			UNITY_BUILD ON
			UNITY_BUILD_MODE BATCH
			UNITY_BUILD_BATCH_SIZE ${MONO_UNITY_BATCH})
		_mono_keep_spdlog_sources_apart("${sources}")
		_mono_keep_windows_sources_apart("${sources}")
	elseif(MONO_SHARED_PCH)
		set_property(GLOBAL APPEND PROPERTY MONO_SHARED_PCH_TARGETS ${target})
	elseif(MONO_PCH AND source_count GREATER pch_min_sources)
		target_precompile_headers(${target} PRIVATE ${MONO_PCH_HEADERS})
	endif()
endfunction()

# Two .gch files for the whole tree instead of one per target.
#
# GCC accepts a .gch in any object compiled with the same code generation flags,
# as long as no macro the .gch tested or used is defined differently. So one is
# enough for every library (-fPIC) and one for every test binary (-fPIE), and
# neither may see a per-target define such as ENGINE_LOG_CATEGORY.
#
# Measured on `dev` over 160 random first-party objects, three interleaved rounds:
# 20.7% less CPU (libraries 16.9%, tests 22.8%). The pair costs about 9 CPU-seconds
# to build and 298 MB in each build tree, and is never stored in ccache.
#
# Call it after every target exists: it needs the finished dependency graph. A
# target that does not reach `core` lacks core's GLM_ defines, so GCC would refuse
# the file; it compiles without one. So does a benchmark, which has its own -O.
# `-Winvalid-pch`, which CMake passes, names any target that stops matching.
function(mono_share_precompiled_headers)
	get_property(targets GLOBAL PROPERTY MONO_SHARED_PCH_TARGETS)
	if(NOT targets)
		return()
	endif()
	get_target_property(coreDefines engine_core INTERFACE_COMPILE_DEFINITIONS)

	# A source each, because no source may be compiled twice (`buildoverlap`).
	# They link vendors only: linking `core`, which uses the .gch, would be a cycle.
	add_library(mono_pch_library OBJECT EXCLUDE_FROM_ALL "${MONO_LIBRARY_DIR}/pch/Library.cpp")
	target_link_libraries(mono_pch_library PRIVATE glm::glm)
	if(TARGET Catch2::Catch2)
		add_library(mono_pch_test OBJECT EXCLUDE_FROM_ALL "${MONO_LIBRARY_DIR}/pch/Test.cpp")
		target_link_libraries(mono_pch_test PRIVATE glm::glm Catch2::Catch2)
		# An object library gets -fPIC; the test executables it stands for get -fPIE.
		set_target_properties(mono_pch_test PROPERTIES POSITION_INDEPENDENT_CODE OFF)
		target_compile_options(mono_pch_test PRIVATE -fPIE)
	endif()
	foreach(holder IN ITEMS mono_pch_library mono_pch_test)
		if(TARGET ${holder})
			# The vendored PCHs stay off, so this is set per target.
			set_target_properties(${holder} PROPERTIES DISABLE_PRECOMPILE_HEADERS OFF)
			target_compile_definitions(${holder} PRIVATE ${coreDefines})
			target_compile_options(${holder} PRIVATE ${MONO_COMPILE_OPTIONS})
			target_precompile_headers(${holder} PRIVATE ${MONO_PCH_HEADERS} ${MONO_SHARED_PCH_HEADERS})
		endif()
	endforeach()

	foreach(target IN LISTS targets)
		get_target_property(type ${target} TYPE)
		get_target_property(links ${target} LINK_LIBRARIES)
		_mono_transitive_deps("${target};${links}" reached)
		if(NOT engine_core IN_LIST reached)
			continue()
		elseif(type STREQUAL "STATIC_LIBRARY")
			set(holder mono_pch_library)
		elseif("Catch2::Catch2" IN_LIST links)
			set(holder mono_pch_test)
		else()
			continue()
		endif()
		set_target_properties(${target} PROPERTIES DISABLE_PRECOMPILE_HEADERS OFF)
		target_precompile_headers(${target} REUSE_FROM ${holder})
	endforeach()
endfunction()

# A source that includes spdlog directly is left out of the concatenation.
#
# **Two files in this repository complete `spdlog::logger` themselves**, because
# `core/Log.hpp` only forward-declares it - `mono.studio/src/Editor.cpp`, which
# installs a sink, and `core/tests/Log.cpp`. Doing that pulls in fmt's full
# `format.h`, which *partially specialises* `formatter<std::basic_string<...>>`.
# Any neighbour compiled before it in the same batch that formatted a
# `std::string` has already instantiated that template, and the specialisation
# then arrives too late:
#
#   spdlog/fmt/bundled/format.h:3943: error: partial specialization of
#   'formatter<basic_string<_CharT, _Traits, _Allocator>, Char>' after
#   instantiation of 'formatter<basic_string<char>, char, void>'
#
# **Detected rather than listed, because of what that message is like.** It
# names a line in a vendored header and no file of ours, and it appears only in
# the two presets that concatenate - so a developer who adds a third sink would
# meet it for the first time in CI, with nothing in the text pointing at what
# they wrote. A grep for the include costs a configure about a fifth of a second
# and cannot go stale.
function(_mono_keep_spdlog_sources_apart sources)
	foreach(source IN LISTS sources)
		file(STRINGS "${source}" hit REGEX "^#include <spdlog/" LIMIT_COUNT 1)
		if(hit)
			set_source_files_properties("${source}" PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
		endif()
	endforeach()
endfunction()

# A source that includes windows.h is left out of the concatenation on Windows.
#
# That header defines plain words as macros, and the ones after it in a batch
# get them too: its `Yield()` erases the name of `engine::parallel::Yield`, and
# the compiler then reports a syntax error in Tasks.hpp. Which file is hit
# depends on batch order, so the includes are detected rather than listed.
# `accesskit.h` is here because it includes windows.h itself.
function(_mono_keep_windows_sources_apart sources)
	if(NOT WIN32)
		return()
	endif()
	foreach(source IN LISTS sources)
		file(STRINGS "${source}" hit
			REGEX "^[ \t]*#[ \t]*include <(windows|winsock2|accesskit)\\.h>" LIMIT_COUNT 1)
		if(hit)
			set_source_files_properties("${source}" PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
		endif()
	endforeach()
endfunction()

# Bind profiler scopes to the product that compiled the call site. Engine
# modules need no definition because Profiling.hpp defaults them to Engine.
function(_mono_bind_profile_owner target name)
	if(name STREQUAL "client")
		target_compile_definitions(${target} PRIVATE
			ENGINE_PROFILE_OWNER=::engine::core::ProfileOwner::Client)
	elseif(name STREQUAL "server")
		target_compile_definitions(${target} PRIVATE
			ENGINE_PROFILE_OWNER=::engine::core::ProfileOwner::Server)
	elseif(name STREQUAL "studio")
		target_compile_definitions(${target} PRIVATE
			ENGINE_PROFILE_OWNER=::engine::core::ProfileOwner::Studio)
	endif()
endfunction()

# ---------------------------------------------------------------------------
# mono_add_library
# ---------------------------------------------------------------------------
#
#   mono_add_library(ecs
#     TIER shared
#     DEPS Engine::core
#   )
#
# Sources are every .cpp under src/. Public headers are include/, private
# headers are src/, and CMake enforces the split rather than trusting it.
function(mono_add_library name)
	cmake_parse_arguments(ARG
		""
		"TIER;NAMESPACE"
		"DEPS;VENDOR;VENDOR_PUBLIC;VENDOR_INCLUDES;DEFINES;SHADER_DEFINES;ALLOW_TIER_ESCAPE;NO_UNITY"
		${ARGN})

	if(NOT ARG_TIER)
		message(FATAL_ERROR "mono_add_library(${name}) needs a TIER.")
	endif()
	list(FIND MONO_KNOWN_TIERS "${ARG_TIER}" known)
	if(known LESS 0)
		message(FATAL_ERROR "mono_add_library(${name}): unknown TIER '${ARG_TIER}'.")
	endif()

	# Engine:: for mono.engine modules. A program's own library - mono.client,
	# mono.server - passes NAMESPACE Mono, because it is a product's library
	# rather than a layer of the engine, and the alias should say so.
	if(NOT ARG_NAMESPACE)
		set(ARG_NAMESPACE Engine)
	endif()

	if(ARG_NAMESPACE STREQUAL "Engine")
		set(target engine_${name})
	else()
		set(target ${name}_lib)
	endif()

	file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
	file(GLOB_RECURSE headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp")
	_mono_select_platform_sources(sources)

	if(sources)
		add_library(${target} STATIC ${sources} ${headers})
		set_property(TARGET ${target} PROPERTY STATIC_LIBRARY_OPTIONS "${MONO_ARCHIVE_OPTIONS}")
	else()
		# Header-only modules still need a target so that tiers and the
		# dependency graph stay complete.
		add_library(${target} INTERFACE)
	endif()
	add_library(${ARG_NAMESPACE}::${name} ALIAS ${target})

	set_property(TARGET ${target} PROPERTY MONO_TIER "${ARG_TIER}")
	set_property(TARGET ${target} PROPERTY MONO_MODULE_NAME "${name}")
	set_property(TARGET ${target} PROPERTY MONO_DEPS "${ARG_DEPS};${ARG_VENDOR};${ARG_VENDOR_PUBLIC}")
	set_property(TARGET ${target} PROPERTY MONO_DECLARED_DEPS "${ARG_DEPS}")
	set_property(TARGET ${target} PROPERTY MONO_ESCAPES "${ARG_ALLOW_TIER_ESCAPE}")
	set_property(GLOBAL APPEND PROPERTY MONO_ALL_MODULES ${name})
	set_property(GLOBAL PROPERTY MONO_TARGET_${name} ${target})
	set_property(GLOBAL APPEND PROPERTY MONO_TIERED_TARGETS ${target})

	# Checked here for the immediate feedback, and again at the end of the
	# configure by mono_check_all_tiers - see the comment on that function.
	_mono_check_tiers(${target} "${ARG_TIER}" "${ARG_DEPS}" "${ARG_ALLOW_TIER_ESCAPE}")

	if(sources)
		target_compile_features(${target} PUBLIC cxx_std_20)
		target_include_directories(${target}
			PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/include"
			PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
		# VENDOR is private and VENDOR_PUBLIC is not. A vendor type appearing in
		# a public header is the only reason to reach for the second one, and
		# every use of it widens what the rest of the engine can see.
		target_link_libraries(${target}
			PUBLIC ${ARG_DEPS} ${ARG_VENDOR_PUBLIC}
			PRIVATE ${ARG_VENDOR})
		if(ARG_VENDOR_INCLUDES)
			target_include_directories(${target} SYSTEM PRIVATE ${ARG_VENDOR_INCLUDES})
		endif()
		if(ARG_DEFINES)
			target_compile_definitions(${target} PUBLIC ${ARG_DEFINES})
		endif()

		# **The module's own name, so that 711 log call sites gained a category
		# without one of them being edited to say so.** `ENGINE_LOG_CATEGORY` is
		# what `ENGINE_INFO` and its siblings pass to the macro, and one
		# definition here is the whole of "one category per module by
		# convention" - a convention the build applies rather than one somebody
		# remembers. A file logging on behalf of another area passes a category
		# explicitly to `ENGINE_LOG`.
		#
		# PRIVATE, because a category is a property of the translation unit that
		# writes the line and not of anything it links: a header of this
		# module's, logging from inside another module's source, is that other
		# module's line to explain.
		target_compile_definitions(${target} PRIVATE ENGINE_LOG_CATEGORY="${name}")
		_mono_bind_profile_owner(${target} ${name})

		target_compile_options(${target} PRIVATE ${MONO_COMPILE_OPTIONS})
		if(MONO_COMPILE_DEFINITIONS)
			target_compile_definitions(${target} PRIVATE ${MONO_COMPILE_DEFINITIONS})
		endif()

		# **`NO_UNITY` names a source that has to stay a translation unit of its
		# own, and every use of it is a defect somewhere else.** A static archive
		# is searched a member at a time, so an object nothing wants is an object
		# whose unresolved references are never read - and concatenating eight
		# sources into one member makes the whole batch arrive as soon as any one
		# of them is wanted. A module that has been getting away with an
		# undeclared dependency stops getting away with it, in `release` and `ci`
		# only, which is the worst place to find out.
		#
		# So each entry here is a note that says which edge is wrong. The
		# alternative - putting the missing library on every consumer's link line
		# - makes the accident permanent and spreads it.
		foreach(source IN LISTS ARG_NO_UNITY)
			set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/${source}"
				PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
		endforeach()

		_mono_batch_headers(${target} "${sources}" TRUE)
	else()
		target_compile_features(${target} INTERFACE cxx_std_20)
		target_include_directories(${target} INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
		target_link_libraries(${target} INTERFACE ${ARG_DEPS} ${ARG_VENDOR})
		if(ARG_DEFINES)
			target_compile_definitions(${target} INTERFACE ${ARG_DEFINES})
		endif()
	endif()

	_mono_add_shaders(${name} ${target} "${ARG_SHADER_DEFINES}")

	if(MONO_BUILD_TESTS AND IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/tests")
		mono_add_tests(${name} DEPS ${ARG_NAMESPACE}::${name})
	endif()

	if(MONO_BUILD_BENCH AND IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks")
		mono_add_benchmarks(${name} DEPS ${ARG_NAMESPACE}::${name})
	endif()
endfunction()

# The src/ directory a module's own tests or benchmarks may include from.
#
# It is the one beside them, unless PRIVATE_OF names the module target they
# belong to: `mono.complexsims/suites` holds the suites of `physics` and
# `deform` while their sources stay in `mono.engine`.
function(_mono_reach_private_headers target owner)
	set(directory "${CMAKE_CURRENT_SOURCE_DIR}")
	if(owner)
		get_target_property(directory ${owner} SOURCE_DIR)
	endif()
	if(IS_DIRECTORY "${directory}/src")
		target_include_directories(${target} PRIVATE "${directory}/src")
	endif()
endfunction()

# ---------------------------------------------------------------------------
# mono_add_tests
# ---------------------------------------------------------------------------
#
# One Catch2 binary per module, over every .cpp in that module's tests/. The
# binary links mono_test_main, which handles --mono-suites before handing the
# command line to Catch2 - that listing is what mono.tools/testrunner reads.
function(mono_add_tests name)
	cmake_parse_arguments(ARG "" "PRIVATE_OF" "DEPS" ${ARGN})

	file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")
	if(NOT sources)
		return()
	endif()

	set(target test_${name})
	add_executable(${target} ${sources})
	target_link_libraries(${target} PRIVATE ${ARG_DEPS} Engine::testmain Catch2::Catch2)
	# Checked-in fixtures are found through `engine::testing::SourceRoot()`. A
	# define with the checkout path here would keep every test object out of the
	# cache the other checkouts share; `buildoverlap --check` refuses one.
	target_compile_definitions(${target} PRIVATE ENGINE_LOG_CATEGORY="${name}")
	_mono_bind_profile_owner(${target} ${name})
	target_compile_options(${target} PRIVATE ${MONO_COMPILE_OPTIONS})
	if(MONO_COMPILE_DEFINITIONS)
		target_compile_definitions(${target} PRIVATE ${MONO_COMPILE_DEFINITIONS})
	endif()
	_mono_batch_headers(${target} "${sources}" FALSE)

	# A module's own tests may reach its src/ directory, and only its own tests
	# may. AGENTS.md states the rule this implements: do not widen a public
	# header to make a test easier - link the private one instead. Without this
	# line the only way to test a private type is to publish it, which is the
	# outcome the rule exists to prevent.
	_mono_reach_private_headers(${target} "${ARG_PRIVATE_OF}")
	set_target_properties(${target} PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/tests")

	# The vendored typefaces, for a test of something that reads them.
	#
	# **Same rule as a program's, applied to the one place it was not.** A
	# program links a module that reads font bytes and gets fonts staged beside it; a *test*
	# of `render::GlyphAtlas` linked the same module and got nothing, so every
	# case that needed a real .ttf took its "no staged fonts" branch and passed
	# without asserting anything. A test that skips silently is worse than one
	# that fails: it reports green for a rasteriser nobody ran.
	get_target_property(_mono_test_deps ${target} LINK_LIBRARIES)
	if("Engine::render" IN_LIST _mono_test_deps OR "Engine::ui" IN_LIST _mono_test_deps OR "Engine::gui" IN_LIST _mono_test_deps)
		file(GLOB _mono_test_fonts "${CMAKE_SOURCE_DIR}/mono.vendor/fonts/*.ttf")

		# The directory first, for the reason the program-side copy gives:
		# `copy_if_different` given a destination that does not exist writes a
		# *file* under that name.
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E make_directory "${MONO_STAGE_ROOT}/tests/fonts"
			VERBATIM)

		foreach(_font IN LISTS _mono_test_fonts)
			add_custom_command(TARGET ${target} POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different
					"${_font}" "${MONO_STAGE_ROOT}/tests/fonts/"
				VERBATIM)
		endforeach()
	endif()

	# A renderer test that opts into a real device reads the same compiled
	# resources as a client program. Keep SDL and the shaders out of unrelated
	# suites, but make `test_render` runnable from its staged directory without a
	# full client build happening to have populated another tree first.
	if("Engine::render" IN_LIST _mono_test_deps)
		_mono_stage_renderer_shaders(${target} "${MONO_STAGE_ROOT}/tests")
	endif()

	_mono_transitive_deps("${_mono_test_deps}" _mono_test_all_deps)
	_mono_stage_moltenvk(${target} "${_mono_test_all_deps}" "${MONO_STAGE_ROOT}/tests")

	add_test(NAME ${name} COMMAND ${target})
endfunction()

# A libFuzzer program for one of a module's readers.
#
#   mono_add_fuzzer(<target> SOURCES <files> INSTRUMENT <engine targets> [LINK <targets>])
#
# INSTRUMENT names every module the input runs through. They are built with coverage
# and sanitizers themselves, so a reader spread over a module needs no list of its
# files, and an undefined operation in one stops the run as a crash does.
function(mono_add_fuzzer target)
	cmake_parse_arguments(ARG "" "" "SOURCES;INSTRUMENT;LINK" ${ARGN})
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "${target} requires Clang with libFuzzer")
	endif()
	set(checks -fno-sanitize-recover=undefined -fno-omit-frame-pointer -O1 -g)
	foreach(module IN LISTS ARG_INSTRUMENT)
		get_target_property(done ${module} MONO_FUZZ_INSTRUMENTED)
		if(NOT done)
			target_compile_options(${module} PRIVATE -fsanitize=fuzzer-no-link,address,undefined ${checks})
			set_target_properties(${module} PROPERTIES MONO_FUZZ_INSTRUMENTED ON)
		endif()
	endforeach()
	add_executable(${target} ${ARG_SOURCES})
	target_link_libraries(${target} PRIVATE ${ARG_INSTRUMENT} ${ARG_LINK})
	target_compile_options(${target} PRIVATE -fsanitize=fuzzer,address,undefined ${checks})
	target_link_options(${target} PRIVATE -fsanitize=fuzzer,address,undefined)
	set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/fuzz")
endfunction()

# ---------------------------------------------------------------------------
# mono_add_benchmarks
# ---------------------------------------------------------------------------
#
# One binary per module, over every .cpp in that module's benchmarks/. The same
# shape as mono_add_tests and deliberately so: a benchmark declares
# `TEST_SUITE_ID`, answers `--mono-suites`, and is signed and selected by the
# machinery that already selects tests. A second discovery mechanism would be a
# second thing to keep correct, and the neglected one would be the one that
# silently stopped re-running.
#
# Staged into bench/ rather than tests/, so `just test` never runs a benchmark
# and `just bench` never runs a test - the two answer different questions and a
# suite that did both would be slow at one and imprecise at the other.
function(mono_add_benchmarks name)
	cmake_parse_arguments(ARG "" "PRIVATE_OF" "DEPS" ${ARGN})

	file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/*.cpp")
	if(NOT sources)
		return()
	endif()

	set(target bench_${name})
	add_executable(${target} ${sources})
	target_link_libraries(${target} PRIVATE ${ARG_DEPS} Engine::benchmain)
	target_compile_definitions(${target} PRIVATE ENGINE_LOG_CATEGORY="${name}")
	_mono_bind_profile_owner(${target} ${name})
	_mono_batch_headers(${target} "${sources}" FALSE)

	# Optimised whatever the preset says, because a debug build measures the
	# debug build. A benchmark run against unoptimised code reports a number
	# that has no relationship to the one anybody ships, and the danger is not
	# that it is slower - it is that the *ratios* between two implementations
	# invert.
	#
	# **-O3, matching `release`, and the two must not drift.** This line said
	# -O2 while `release` inherited -O2 from RelWithDebInfo, so they agreed by
	# coincidence rather than by construction - and when `release` moved to -O3
	# this became the one place that would have gone on reporting the old
	# number. A benchmark compiled differently from the thing it is a benchmark
	# of measures a binary nobody ships, which is the same failure as measuring
	# a debug build and is harder to notice. If `release` changes level again,
	# change it here in the same commit.
	target_compile_options(${target} PRIVATE ${MONO_COMPILE_OPTIONS})
	if(MONO_COMPILE_DEFINITIONS)
		target_compile_definitions(${target} PRIVATE ${MONO_COMPILE_DEFINITIONS})
	endif()
	if(NOT MSVC)
		target_compile_options(${target} PRIVATE -O3 -g)
	endif()

	# A module's own benchmarks may reach its src/ directory, for the same
	# reason its tests may: measuring a private type must not require
	# publishing it.
	_mono_reach_private_headers(${target} "${ARG_PRIVATE_OF}")

	set_target_properties(${target} PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/bench")

	# A renderer benchmark may own a real device, so it needs the same built-in
	# shaders a renderer program stages beside its executable. This remains a
	# build dependency: running the benchmark still decides whether to open SDL.
	if("Engine::render" IN_LIST ARG_DEPS)
		_mono_stage_renderer_shaders(${target} "${MONO_STAGE_ROOT}/bench")
	endif()
	_mono_transitive_deps("${ARG_DEPS}" _mono_bench_all_deps)
	_mono_stage_moltenvk(${target} "${_mono_bench_all_deps}" "${MONO_STAGE_ROOT}/bench")
endfunction()

# ---------------------------------------------------------------------------
# mono_add_program
# ---------------------------------------------------------------------------
#
# A program is a thin main over libraries. It stages into its own directory - binary,
# typefaces and the shaders of every module it links, and nothing else. A server/ directory
# that has grown a shaders/ folder is a link-line mistake anyone can see.
#
# STANDALONE marks one that ships. With MONO_SINGLE_FILE it is staged as a binary alone and
# carries those files, and the demos where it runs them, inside itself (`Bundle.cmake`).
function(mono_add_program name)
	cmake_parse_arguments(ARG
		"NO_STAGED_ICON;STANDALONE"
		"TIER;SOURCE"
		"DEPS;VENDOR;ALLOW_TIER_ESCAPE"
		${ARGN})

	if(NOT ARG_TIER)
		message(FATAL_ERROR "mono_add_program(${name}) needs a TIER.")
	endif()
	if(NOT ARG_SOURCE)
		set(ARG_SOURCE "app/main.cpp")
	endif()

	set(target ${name})
	add_executable(${target} "${CMAKE_CURRENT_SOURCE_DIR}/${ARG_SOURCE}")
	# Windows reads an executable's icon from its resource table. Keep the
	# resource beside each program's generated build files so one source icon
	# remains the asset for every shipped application.
	if(WIN32)
		set(MONO_PROGRAM_ICON "${CMAKE_SOURCE_DIR}/assets/small-icon.ico")
		set(MONO_PROGRAM_RESOURCE "${CMAKE_CURRENT_BINARY_DIR}/${target}.rc")
		configure_file(
			"${MONO_LIBRARY_DIR}/ProgramIcon.rc.in"
			"${MONO_PROGRAM_RESOURCE}"
			@ONLY)
		target_sources(${target} PRIVATE "${MONO_PROGRAM_RESOURCE}")
	endif()
	target_compile_features(${target} PRIVATE cxx_std_20)
	target_link_libraries(${target} PRIVATE ${ARG_DEPS} ${ARG_VENDOR})
	target_compile_definitions(${target} PRIVATE ENGINE_LOG_CATEGORY="${name}")
	_mono_bind_profile_owner(${target} ${name})
	target_compile_options(${target} PRIVATE ${MONO_COMPILE_OPTIONS})
	if(MONO_COMPILE_DEFINITIONS)
		target_compile_definitions(${target} PRIVATE ${MONO_COMPILE_DEFINITIONS})
	endif()

	set_property(TARGET ${target} PROPERTY MONO_TIER "${ARG_TIER}")
	set_property(TARGET ${target} PROPERTY MONO_DEPS "${ARG_DEPS};${ARG_VENDOR}")
	set_property(TARGET ${target} PROPERTY MONO_DECLARED_DEPS "${ARG_DEPS}")
	set_property(TARGET ${target} PROPERTY MONO_ESCAPES "${ARG_ALLOW_TIER_ESCAPE}")
	set_property(GLOBAL APPEND PROPERTY MONO_ALL_PROGRAMS ${name})
	set_property(GLOBAL APPEND PROPERTY MONO_TIERED_TARGETS ${target})

	_mono_check_tiers(${target} "${ARG_TIER}" "${ARG_DEPS}" "${ARG_ALLOW_TIER_ESCAPE}")

	set(stage "${MONO_STAGE_ROOT}/${name}")
	set_target_properties(${target} PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${stage}"
		LIBRARY_OUTPUT_DIRECTORY "${stage}")

	_mono_transitive_deps("${ARG_DEPS}" all_deps)
	if(ARG_STANDALONE AND MONO_SINGLE_FILE)
		_mono_bundle_dependencies(${target} "${ARG_TIER}" "${ARG_NO_STAGED_ICON}" "${all_deps}")
		return()
	endif()

	# `NO_STAGED_ICON` is for a program that reads none.
	if(ARG_TIER STREQUAL "client" AND NOT ARG_NO_STAGED_ICON)
		# Name the staged file itself, so a null build stays null and a deleted
		# icon is restored without relinking the program.
		set(icon_source "${CMAKE_SOURCE_DIR}/assets/small-icon.png")
		set(icon_staged "${stage}/icon.png")
		add_custom_command(
			OUTPUT "${icon_staged}"
			COMMAND ${CMAKE_COMMAND} -E make_directory "${stage}"
			COMMAND ${CMAKE_COMMAND} -E copy_if_different "${icon_source}" "${icon_staged}"
			DEPENDS "${icon_source}"
			COMMENT "Staging application icon into ${stage}"
			VERBATIM)
		add_custom_target(${name}_stage_icon ALL DEPENDS "${icon_staged}")
		add_dependencies(${target} ${name}_stage_icon)
	endif()

	# Shaders reach a program the same way code does: only from modules it links.
	set(shader_modules "")
	set(shader_staged "")
	foreach(dep IN LISTS all_deps)
		get_target_property(dir ${dep} MONO_SHADER_DIR)
		if(NOT dir)
			continue()
		endif()
		get_target_property(module ${dep} MONO_MODULE_NAME)
		list(APPEND shader_modules "${module}")
		_mono_stage_shader_sources(${dep} "${stage}" module_staged)
		list(APPEND shader_staged ${module_staged})
	endforeach()

	# A module this program no longer links leaves a whole directory behind, and
	# the per-module sweep above cannot see it - there is no command for a module
	# that is not on the link line. Configure time, for `_mono_add_shaders`'
	# reason: the link row is known here and changes to it re-run the configure.
	_mono_prune_directory("${stage}/shaders" "${shader_modules}")

	if(shader_staged)
		# A target of its own rather than a POST_BUILD command, so that a shader-only edit
		# still stages without the program relinking.
		add_custom_target(${name}_stage_shaders ALL DEPENDS ${shader_staged})

		# The program depends on the staging, not the other way round.
		#
		# Reversed, `ALL` still stages it on a full build - and `cmake --build
		# --target client` does not, because nothing it was asked for depends on
		# it. That is exactly what `just run` asks for, so a fresh preset built
		# the client, skipped its shaders, and failed at startup with four
		# "shader not found" lines and no clue that a whole target had been
		# missed. A full build had always happened to run first.
		add_dependencies(${target} ${name}_stage_shaders)
	endif()

	# The vendored typefaces, for a program that draws an interface.
	#
	# Same rule as the shaders: staged because the program links the thing that
	# reads them, not because somebody remembered. A program with no `ui` on its
	# link line has nothing that opens a .ttf, and staging three megabytes of
	# fonts into a dedicated server would be three megabytes of a claim that it
	# draws.
	# **Either module reads them now, and the gate says so rather than naming
	# one.** `engine_ui` opens the .ttf files through imgui's atlas; since v0.8
	# `render::GlyphAtlas` opens the same four directly, so that a shipped
	# client can draw a `ScreenGui` without linking the editor's toolkit. A gate
	# that still named only `ui` staged nothing for a program that draws text
	# through the other one - and the symptom is a client whose interface has no
	# glyphs in it.
	list(FIND all_deps engine_ui links_ui)
	list(FIND all_deps engine_render links_render)
	if(links_ui GREATER_EQUAL 0 OR links_render GREATER_EQUAL 0)
		file(GLOB _mono_fonts "${CMAKE_SOURCE_DIR}/mono.vendor/fonts/*.ttf")

		# The directory first. `copy_if_different` given a destination that does
		# not exist writes a *file* under that name, so without this the staged
		# tree grows a file called `fonts` holding one typeface and the next copy
		# overwrites it - which fails as "not a directory" a long way from here.
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E make_directory "${stage}/fonts"
			VERBATIM)

		foreach(_font IN LISTS _mono_fonts)
			add_custom_command(TARGET ${target} POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_font}" "${stage}/fonts/"
				VERBATIM)
		endforeach()
	endif()

	_mono_stage_moltenvk(${target} "${all_deps}" "${stage}")
endfunction()

# Gives a program that ships as one file what `mono_add_program` would have staged beside it.
function(_mono_bundle_dependencies target tier no_icon all_deps)
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT MSVC)
		# The compiler's runtime is newer than what an older distribution has.
		target_link_options(${target} PRIVATE -static-libstdc++ -static-libgcc)
	endif()

	set(carries FALSE)
	if(tier STREQUAL "client" AND NOT no_icon)
		mono_bundle_file("${CMAKE_SOURCE_DIR}/assets/small-icon.png" icon.png)
		set(carries TRUE)
	endif()
	if("engine_ui" IN_LIST all_deps OR "engine_render" IN_LIST all_deps)
		file(GLOB fonts CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/mono.vendor/fonts/*.ttf")
		foreach(font IN LISTS fonts)
			get_filename_component(font_name "${font}" NAME)
			mono_bundle_file("${font}" "fonts/${font_name}")
		endforeach()
		set(carries TRUE)
	endif()
	foreach(dep IN LISTS all_deps)
		get_target_property(dir ${dep} MONO_SHADER_DIR)
		if(NOT dir)
			continue()
		endif()
		get_target_property(module ${dep} MONO_MODULE_NAME)
		get_target_property(sources ${dep} MONO_SHADER_SOURCES)
		get_target_property(settings ${dep} MONO_SHADER_SETTINGS)
		foreach(source IN LISTS sources)
			mono_bundle_file("${dir}/${source}" "shaders/${module}/${source}")
		endforeach()
		mono_bundle_file("${settings}" "shaders/${module}/settings.txt")
		set_property(GLOBAL APPEND PROPERTY MONO_BUNDLE_CHECKS ${dep}_shaders)
		set(carries TRUE)
	endforeach()
	if(APPLE AND "MoltenVK-runtime" IN_LIST all_deps)
		get_target_property(driver MoltenVK-runtime MONO_RUNTIME_FILE)
		mono_bundle_file("${driver}" libMoltenVK.dylib)
		set(carries TRUE)
	endif()
	if("engine_examples" IN_LIST all_deps)
		mono_bundle_program(${target} DEMOS)
	elseif(carries)
		mono_bundle_program(${target})
	endif()
endfunction()

# A Vulkan presentation executable on Apple needs the portability driver beside
# it. The renderer names the runtime only to declare that packaging edge; SDL
# opens it dynamically, from the path `Renderer::Initialise` names.
#
# `deps` comes from _mono_transitive_deps, which resolves aliases, so the test
# is for the real target name rather than `MoltenVK::Runtime`.
function(_mono_stage_moltenvk target deps stage)
	if(NOT APPLE OR NOT "MoltenVK-runtime" IN_LIST deps)
		return()
	endif()
	get_target_property(driver MoltenVK-runtime MONO_RUNTIME_FILE)
	add_custom_command(TARGET ${target} POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different "${driver}" "${stage}"
		VERBATIM)
endfunction()

# Walks MONO_DEPS breadth-first. Vendor targets have no such property, so the
# walk stops at them, which is what we want - we only care about our own graph
# plus the vendor leaves it reaches.
function(_mono_transitive_deps roots out)
	set(seen "")
	set(queue ${roots})
	while(queue)
		list(POP_FRONT queue current)
		if(NOT TARGET ${current})
			continue()
		endif()
		# Resolve the alias so Engine::core and engine_core are one entry.
		get_target_property(aliased ${current} ALIASED_TARGET)
		if(aliased)
			set(current ${aliased})
		endif()
		list(FIND seen ${current} already)
		if(already GREATER_EQUAL 0)
			continue()
		endif()
		list(APPEND seen ${current})

		get_target_property(deps ${current} MONO_DEPS)
		if(deps AND NOT deps STREQUAL "deps-NOTFOUND")
			list(APPEND queue ${deps})
		endif()
	endwhile()
	set(${out} "${seen}" PARENT_SCOPE)
endfunction()

# Stages the engine's built-in shaders where a renderer test or benchmark opens
# them. The resources module owns both the compile target and the path layout.
function(_mono_stage_renderer_shaders target stage)
	_mono_stage_shader_sources(engine_resources "${stage}" shader_staged)
	add_custom_target(${target}_stage_shaders DEPENDS ${shader_staged})
	add_dependencies(${target} ${target}_stage_shaders)
endfunction()

# ---------------------------------------------------------------------------
# The deferred tier check
# ---------------------------------------------------------------------------

# The check inside mono_add_library runs while the directory is being
# processed, so it can only see targets declared before it. CMake resolves link
# dependencies lazily, which means a forward reference - `ecs` listing
# `Mono::server`, declared two add_subdirectory calls later - passes it in
# silence. That is precisely the violation worth catching, so the whole set is
# re-checked here once every target exists.
#
# Called from the root CMakeLists after the last add_subdirectory.
function(mono_check_all_tiers)
	get_property(targets GLOBAL PROPERTY MONO_TIERED_TARGETS)

	foreach(target IN LISTS targets)
		get_target_property(tier ${target} MONO_TIER)
		get_target_property(deps ${target} MONO_DECLARED_DEPS)
		get_target_property(escapes ${target} MONO_ESCAPES)

		if(NOT deps OR deps STREQUAL "deps-NOTFOUND")
			continue()
		endif()
		if(escapes STREQUAL "escapes-NOTFOUND")
			set(escapes "")
		endif()

		foreach(dep IN LISTS deps)
			if(NOT TARGET ${dep})
				message(FATAL_ERROR
					"${target} lists '${dep}' in DEPS, and no such target exists.\n"
					"  A misspelled dependency links fine - CMake would resolve it as a "
					"bare library name at link time - so it is refused here instead."
				)
			endif()
		endforeach()

		_mono_check_tiers(${target} "${tier}" "${deps}" "${escapes}")
	endforeach()
endfunction()

# ---------------------------------------------------------------------------
# The target graph, for mono.tools/architecture/
# ---------------------------------------------------------------------------

function(mono_write_target_graph path)
	get_property(modules GLOBAL PROPERTY MONO_ALL_MODULES)
	get_property(programs GLOBAL PROPERTY MONO_ALL_PROGRAMS)

	# The options that decide which targets exist at all. Without these, the
	# expectation cannot tell "this module was removed" from "this preset does
	# not build it", and would have to accept both.
	set(json "{\n  \"options\": {")
	set(first TRUE)
	foreach(option IN ITEMS
			MONO_BUILD_CLIENT MONO_BUILD_SERVER MONO_BUILD_CDN
			MONO_BUILD_TESTS MONO_TRACY MONO_OPTIMISE)
		if(${option})
			set(value "true")
		else()
			set(value "false")
		endif()
		if(first)
			set(first FALSE)
		else()
			string(APPEND json ",")
		endif()
		string(APPEND json "\n    \"${option}\": ${value}")
	endforeach()
	string(APPEND json "\n  },\n  \"modules\": {")
	set(first TRUE)
	foreach(module IN LISTS modules)
		get_property(module_target GLOBAL PROPERTY MONO_TARGET_${module})
		_mono_graph_entry(${module_target} "${module}" entry)
		if(first)
			set(first FALSE)
		else()
			string(APPEND json ",")
		endif()
		string(APPEND json "\n    ${entry}")
	endforeach()
	string(APPEND json "\n  },\n  \"programs\": {")

	set(first TRUE)
	foreach(program IN LISTS programs)
		_mono_graph_entry(${program} "${program}" entry)
		if(first)
			set(first FALSE)
		else()
			string(APPEND json ",")
		endif()
		string(APPEND json "\n    ${entry}")
	endforeach()
	string(APPEND json "\n  }\n}\n")

	file(WRITE "${path}" "${json}")
endfunction()

function(_mono_graph_entry target label out)
	get_target_property(tier ${target} MONO_TIER)
	_mono_transitive_deps("${target}" all_deps)

	set(names "")
	foreach(dep IN LISTS all_deps)
		get_target_property(module ${dep} MONO_MODULE_NAME)
		if(module AND NOT module STREQUAL "module-NOTFOUND" AND NOT module STREQUAL "${label}")
			list(APPEND names "\"${module}\"")
		endif()
	endforeach()
	list(SORT names)
	list(JOIN names ", " joined)

	set(${out} "\"${label}\": { \"tier\": \"${tier}\", \"links\": [${joined}] }" PARENT_SCOPE)
endfunction()
