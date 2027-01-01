# atomic-game-engine
#
# This file holds options, tiers and add_subdirectory. Nothing compiles here.
# Where a file goes and what it may depend on is docs/CODE_ARCH.md; how a module
# is declared is mono.build/MonoLibrary.cmake.

cmake_minimum_required(VERSION 3.24)

# The version, from the one file that holds it.
#
# `VERSION` in the repository root is the source of truth, and everything else
# derives: `project(VERSION)` below, `engine::core::Version()` and therefore
# every program's `--version`, the names the release workflow gives its
# artifacts, and the tag it refuses to publish when the two disagree. A number
# spelled in two places is a number that will be bumped in one of them.
#
# Read here rather than passed to `project()` from a variable somebody sets,
# because `project()` cannot read a file and this has to run before it.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" MONO_VERSION LIMIT_COUNT 1)
string(STRIP "${MONO_VERSION}" MONO_VERSION)
if(NOT MONO_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
	message(FATAL_ERROR
		"VERSION holds '${MONO_VERSION}', which is not major.minor.patch.\n"
		"  docs/RELEASING.md is what that file means.")
endif()

# Before project(), which runs the first compiler checks.
include("${CMAKE_CURRENT_SOURCE_DIR}/mono.build/ConfigureLock.cmake")

project(atomic
	VERSION ${MONO_VERSION}
	DESCRIPTION "A 3D game engine for Roblox developers"
	LANGUAGES C CXX)

# Editing VERSION has to re-run the configure, or `project(VERSION)` keeps the
# number from whenever the cache was written and `--version` reports a build
# that no longer exists. Only settable after project().
set_property(DIRECTORY APPEND
	PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

# One compiler for every Linux build: GCC. Generated output depends on it
# (`ecs::HasPadding` needs `__builtin_clear_padding`, which clang lacks, so
# docs/engine/ECS_COMPONENTS.md reads differently under clang), and `just check`
# compares builds against files the GCC `ci` preset wrote. The libFuzzer builds
# are the exception, since libFuzzer is clang-only; they arrive with a
# MONO_FUZZ_* option set on the command line. A cross build ships nothing and
# takes the compiler its toolchain file names.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND
   NOT CMAKE_CROSSCOMPILING AND
   NOT (MONO_FUZZ_GUI OR MONO_FUZZ_BAKE OR MONO_FUZZ_SHADER OR MONO_FUZZ_PRESENTATION OR
        MONO_FUZZ_PORTAL_EXCHANGE OR MONO_FUZZ_WEATHER OR MONO_FUZZ_PROCEDURAL OR
        MONO_FUZZ_PROCEDURAL_DESCRIPTION OR MONO_FUZZ_PROCEDURAL_STATE OR MONO_FUZZ_VIDEO OR
        MONO_FUZZ_SCENE OR MONO_FUZZ_INPUT_ACTIONS OR MONO_FUZZ_DEVICE_FEED OR
        MONO_FUZZ_SURFACE_MASKS OR MONO_FUZZ_VEGETATION OR MONO_FUZZ_CELL_BUNDLE OR
        MONO_FUZZ_ASSETS OR MONO_FUZZ_WATER OR MONO_FUZZ_SHARDS OR MONO_FUZZ_PEERS))
	message(FATAL_ERROR
		"Linux builds use GCC; this configure picked ${CMAKE_CXX_COMPILER_ID} (${CMAKE_CXX_COMPILER}).\n"
		"  Reconfigure without a compiler override: `cmake --preset <name> --fresh`.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(MONO_BUILD_CLIENT "Build the client program"    ON)
option(MONO_BUILD_SERVER "Build the server program"    ON)
option(MONO_BUILD_CDN    "Build the content origin"    ON)
option(MONO_BUILD_TESTS  "Build the test binaries"     ON)
# Off by default. A benchmark is built to be *run*, and a build that produces
# binaries nobody times is a longer build for nothing - `just bench` turns it on
# for the preset it uses.
option(MONO_BUILD_BENCH  "Build the benchmark binaries" OFF)
# On in `release`. Off elsewhere: with loose files a changed shader or demo needs no link.
option(MONO_SINGLE_FILE  "Put what a shipped program reads inside it, so that it is one file" OFF)
# Set by the `sims` presets, which turn every program off as well.
option(MONO_SIMS_ONLY    "Configure physics, deform and what they link, and nothing else" OFF)
option(MONO_TRACY        "Compile in the Tracy client" ON)
option(MONO_FUZZ_SCENE "Build the readers of rows, graphs and baked programs with libFuzzer and sanitizers" OFF)
option(MONO_WERROR       "Treat warnings as errors"    OFF)

# The heap profiler's allocator hooks - core/HeapProfile.hpp.
#
# On by default and off in `release`, which is the opposite of how the two
# optimisation-ish switches above are arranged, and deliberately: a developer
# build should be able to answer "what is holding this memory" without being
# reconfigured first, and a shipped build should not pay a 32-byte header on
# every allocation in the process.
#
# **It cannot be a runtime switch.** A block allocated with no header and freed
# through the tracking `operator delete` would have four words of somebody
# else's memory read as its header, so the decision is made once for a whole
# program. `bench` turns it back on over `release`, because the runaway
# benchmark is the one measurement that needs both the optimiser and the hooks.
option(MONO_HEAP_PROFILE "Track every allocation and attribute it to a tag" ON)

# The severity a build compiles log statements in at.
#
# **A statement below this floor is removed by the preprocessor, not skipped at
# runtime.** `ENGINE_TRACE` under a `debug` floor expands to a `sizeof` of a
# call that never happens: the arguments are still type-checked and the format
# string is still verified, and no instruction is emitted - so the eight trace
# sites in the tree cost a shipped build nothing at all, and neither does the
# ninth somebody adds in a loop.
#
# `trace` everywhere except `release` and `bench`, which compile at `debug`.
# Not `info`, because a release build somebody is debugging in the field should
# still be able to answer `--log net=debug` without being rebuilt.
#
# Public on `Engine::core`, like `MONO_HEAP_PROFILE` and for a weaker version of
# its reason: the floor only affects call sites, so a mismatch is confusing
# rather than corrupting - but "which statements does this build contain" should
# have one answer per program.
set(MONO_LOG_LEVEL "trace" CACHE STRING "Lowest severity compiled into log statements")
set_property(CACHE MONO_LOG_LEVEL PROPERTY STRINGS trace debug info warning error off)

if(MONO_LOG_LEVEL STREQUAL "trace")
	set(MONO_LOG_LEVEL_NUMBER 0)
elseif(MONO_LOG_LEVEL STREQUAL "debug")
	set(MONO_LOG_LEVEL_NUMBER 1)
elseif(MONO_LOG_LEVEL STREQUAL "info")
	set(MONO_LOG_LEVEL_NUMBER 2)
elseif(MONO_LOG_LEVEL STREQUAL "warning")
	set(MONO_LOG_LEVEL_NUMBER 3)
elseif(MONO_LOG_LEVEL STREQUAL "error")
	set(MONO_LOG_LEVEL_NUMBER 4)
elseif(MONO_LOG_LEVEL STREQUAL "off")
	set(MONO_LOG_LEVEL_NUMBER 5)
else()
	message(FATAL_ERROR
		"MONO_LOG_LEVEL is '${MONO_LOG_LEVEL}'. It is trace, debug, info, warning, error or off.")
endif()

# `ENGINE_ASSERT` - core/Assert.hpp.
#
# On by default and off in `release`, exactly as the heap profiler is arranged
# and for the same argument: a developer build should check its invariants
# without being reconfigured first, and a shipped build should not pay for a
# check on a path that is hot. `ENGINE_UNREACHABLE` and `ENGINE_ENSURE` are
# unaffected - they are compiled in whatever this says, because neither has
# anywhere to carry on to and both are on cold paths.
option(MONO_ASSERTS "Check ENGINE_ASSERT conditions" ON)

# `core::TestHook` and the test hook family - core/TestHook.hpp.
#
# On by default and off in `release` and every archive built from it, because a
# shipped program must not contain a switch that forces a fault. `bench` and
# `release-tests` turn it back on over `release`: they are what arms the hooks.
option(MONO_TEST_HOOKS "Compile the test hook family" ON)

# Off by default, and the `release` preset is the one place it goes back on.
#
# First-party code is built at -O0 so that a profile measures what the engine
# does rather than what the optimiser rescued. An algorithm that is only fast
# at -O2 is a slow algorithm with a fast compiler, and the point of measuring
# every day is to find that out on the day it lands.
#
# This applies to our targets only. Vendored SDL and Tracy keep the
# build type's own flags, because unoptimised vendor code would dominate every
# measurement with cost we are not going to change.
option(MONO_OPTIMISE     "Optimise first-party targets" OFF)

# What `MONO_OPTIMISE` means, when it is on.
#
# **Three levels, and the middle one exists for the shipped diagnostic build.**
# `release` wants 3 for the reason the branch below argues at length. `dist-dev`
# wants 1: it is the build somebody runs when the shipped one misbehaves, so it
# keeps the heap profiler and the frame pointer, and an optimiser that inlines
# less leaves a stack that a report can name functions from. `-O0` is not the
# alternative - a build nobody can play is a build nobody reports from.
#
# A string rather than a second option, because "which level" has more than two
# answers and a `MONO_OPTIMISE_LIGHTLY` boolean beside `MONO_OPTIMISE` would be
# two switches that can disagree.
set(MONO_OPTIMISE_LEVEL "3" CACHE STRING "Optimisation level for first-party targets when MONO_OPTIMISE is on")
set_property(CACHE MONO_OPTIMISE_LEVEL PROPERTY STRINGS 1 2 3)

# How much debug information first-party objects carry.
#
# **`line-tables` is `-g1`, and it is a third of the compile off the heaviest
# translation units for something no preset that sets it was using.** Measured
# on this machine against the eight heaviest first-party sources, `release`
# flags, ccache bypassed, best of three, at a load average of 11:
#
#   | debug info | CPU     | objects |
#   |------------|---------|---------|
#   | `-g` full  | 60.3 s  | 96.2 MB |
#   | `-g1`      | 41.6 s  | 20.6 MB |
#   | `-g0`      | 40.4 s  |  6.0 MB |
#
# **The third row is why there is no `none`.** Dropping debug information
# altogether buys 1.2 CPU-seconds more, 2.8%, and costs every backtrace its
# file and line. `-g1` keeps function descriptions and the line-number table
# and drops only the local-variable and type information a live debugger needs,
# so a core file from a shipped build still symbolicates.
#
# **`full` in `dev`, and that is the whole of the preset split.** `dev` is where
# a debugger is attached and where `-g1` would take away exactly what a debugger
# reads; it is also `-O0`, where the same measurement is 15% rather than 31%. So
# `release` and `ci` set `line-tables` - one is shipped and one is read as a log
# - and `dist-dev` sets it back to `full`, because that preset exists to be the
# build somebody diagnoses.
#
# **Nothing here on MSVC, and not by oversight.** MSVC has no line-tables-only
# mode, so there is no flag for the middle value to map to. Its debug format is
# selected with the compiler-cache setup below instead.
#
# Applied through MONO_COMPILE_OPTIONS below, which is first-party only, so
# vendored code keeps whatever the build type gave it. Its `-g1` lands after the
# build type's `-g` on the command line and the last one wins.
# Compile each first-party target as a handful of concatenated translation units
# rather than one per source file.
#
# **The largest remaining build-time lever, and it is a trade rather than a
# win.** A unity build pays the header cost once per batch instead of once per
# file, and 72% of this repository's first-party compile cost is the frontend.
# What it costs back is incremental rebuild: touching one file rebuilds its
# whole batch, so a preset a developer edits in should not have it. Hence
# `release` and `ci`, which build everything once, and not `dev`, `server` or
# `cdn`, which are the presets an incremental rebuild happens in.
#
# Measured on this machine over the 45 library targets, `Debug` flags, ccache
# bypassed, twelve concurrent compiles at a load average of 15 to 22:
#
#   |                     | units | wall   | CPU     |
#   |---------------------|-------|--------|---------|
#   | one file per unit   |   469 | 49.3 s | 486.1 s |
#   | eight files per unit|    81 | 22.3 s | 201.1 s |
#
# **59% off CPU and 55% off wall.** The wall figure is the one that depends on
# the machine: 81 units across 24 cores leaves a longer tail than 469 do, and an
# earlier run at ten concurrent compiles gave 36% of CPU rather than 59%. CPU is
# what a CI runner with two cores actually pays.
#
# **It also changes what a translation unit is, which is a behaviour change in
# exactly one way.** A `static` or anonymous-namespace name that was private to
# one file becomes visible to the seven beside it, so two files in a batch that
# each declared a local `Trimmed` now declare it twice. Every such collision in
# this tree was resolved by renaming one of the two, never by making something
# non-static: the whole point of the name being private is that nothing outside
# the file may reach it, and widening the linkage to satisfy the build would
# trade a compile error for a linker one nobody would look for.
option(MONO_UNITY_BUILD "Compile first-party targets as concatenated translation units" OFF)

# How many source files land in one concatenated unit.
#
# Eight is CMake's own default and is kept. A larger batch shares more headers
# and costs more memory per compiler process, and it also coarsens the rebuild -
# a batch is the unit that is redone when one file in it changes.
set(MONO_UNITY_BATCH "8" CACHE STRING "Source files per concatenated translation unit")

# A precompiled header of the standard library, for the presets that do not get
# a unity build.
#
# **The same job as the unity build and a smaller share of it, so the two do not
# both run.** Measured at 10.4% of first-party compile CPU across three modules,
# against 59% for the unity build measured the same way - which ranks it below
# rather than above, the opposite of the usual intuition about precompiled
# headers and the reason the number was taken rather than assumed.
# `mono.build/MonoLibrary.cmake` carries the table and the header list.
#
# On by default, so `dev`, `server` and `cdn` get it and `release` and `ci` get
# the unity build instead. Nothing to configure per preset: the choice follows
# from `MONO_UNITY_BUILD`.
#
# ccache handles a PCH compile only where `sloppiness` permits it, which the
# launcher below already sets for the two vendored targets that carry one.
# Under GCC with ccache, the launcher block turns per-target PCHs off; it says why.
option(MONO_PCH "Precompile the standard headers, where there is no unity build" ON)

# GCC on Linux shares two .gch files between all first-party targets instead. See
# mono_share_precompiled_headers. A preset with a unity build never gets them, so
# `ci` still compiles each test source against only the headers it includes.
set(MONO_SHARED_PCH OFF)
if(MONO_PCH AND NOT MONO_UNITY_BUILD AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND
	CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
	set(MONO_SHARED_PCH ON)
endif()

set(MONO_DEBUG_INFO "full" CACHE STRING "Debug information in first-party objects: full or line-tables")
set_property(CACHE MONO_DEBUG_INFO PROPERTY STRINGS full line-tables)
if(NOT MONO_DEBUG_INFO MATCHES "^(full|line-tables)$")
	message(FATAL_ERROR
		"MONO_DEBUG_INFO is '${MONO_DEBUG_INFO}'. It is full or line-tables.")
endif()

# Keep full debug information in a `.dwo` beside each object instead of copying
# it into every program that links the object.
#
# Every test and program links the engine statically, so without this each of
# about thirty binaries carries its own copy of the engine's debug information.
# Measured on `dev` over `client`, `test_ecs` and `test_scene`, ccache warm:
#
#   |              | `client` | build dir | edit one engine file, relink |
#   |--------------|----------|-----------|------------------------------|
#   | stock        | 413 MB   | 5.7 GB    | 2.2 s                        |
#   | split DWARF  | 189 MB   | 4.8 GB    | 1.0 s                        |
#
# gdb resolves lines, types and scopes the same from both. `.debug_line` stays
# in the program, so Tracy and crash backtraces keep file and line.
#
# **Only for a build that is not shipped.** The `.dwo` files stay in the build
# directory, so a packaged program would arrive without them. `dist-dev`
# packages a `full` build and turns this off.
#
# Applied to vendored code too, through the directory's compile options, since
# vendors take the build type's full `-g` and are linked into every program.
# So on for every Debug build, `line-tables` or not: `dev` and `ci` then share
# each vendored object through ccache instead of compiling it once each.
set(mono_split_dwarf_default OFF)
if((MONO_DEBUG_INFO STREQUAL "full" OR CMAKE_BUILD_TYPE STREQUAL "Debug") AND
	NOT MSVC AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
	CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
	set(mono_split_dwarf_default ON)
endif()
option(MONO_SPLIT_DWARF "Keep full debug information in .dwo files beside objects" ${mono_split_dwarf_default})
if(MONO_SPLIT_DWARF)
	add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-gsplit-dwarf>)
endif()

# Drop the functions and data no program reaches from optimised Linux builds:
# one section per function and per object, and the linker keeps only the
# sections something refers to. Vendored code gets it too, since most of what a
# program links and never calls is library code. Only optimised builds, so the
# dev loop pays nothing; dev already has `-ffunction-sections` for
# `just dead-code` but links everything.
option(MONO_GC_SECTIONS "Remove unreferenced code and data from optimised Linux programs" ON)
if(MONO_GC_SECTIONS AND MONO_OPTIMISE AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
	CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
	add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-ffunction-sections> $<$<COMPILE_LANGUAGE:C,CXX>:-fdata-sections>)
	add_link_options(LINKER:--gc-sections)
endif()

# On: compile shaders with the glslc built from mono.vendor/shaderc. Off: find
# one on PATH.
#
# On by default because it removes glslc from the prerequisite list - a fresh
# clone needs CMake, Ninja and a C++ compiler and nothing else - and because a
# pinned compiler makes the SPIR-V reproducible. Two machines with different
# Vulkan SDKs otherwise produce different bytes from the same source, which is
# a difference nobody looks for.
#
# The cost is real: the first configure of a client preset builds glslang and
# SPIRV-Tools. Turn it off for a faster first build if you have glslc already.
option(MONO_VENDORED_GLSLC "Compile shaders with the vendored shaderc" ON)

# Libraries are intermediate; programs are products. Each program stages into a
# directory that is runnable as it stands.
set(MONO_STAGE_ROOT "${CMAKE_BINARY_DIR}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${MONO_STAGE_ROOT}/lib")
set(MONO_SHADER_STAGE "${CMAKE_BINARY_DIR}/shaderstage")

# Compiled shaders are cached outside the build trees, in the main checkout. A
# linked worktree's `.git` is a file naming the repository it belongs to, so
# every worktree finds the same directory and compiles only what differs.
set(MONO_SHADER_CACHE_DIR "${CMAKE_SOURCE_DIR}/.cache/shaders")
if(EXISTS "${CMAKE_SOURCE_DIR}/.git" AND NOT IS_DIRECTORY "${CMAKE_SOURCE_DIR}/.git")
	file(READ "${CMAKE_SOURCE_DIR}/.git" git_link)
	if(git_link MATCHES "^gitdir: (/.+)/\\.git/worktrees/[^/\n]+\n*$" AND IS_DIRECTORY "${CMAKE_MATCH_1}")
		set(MONO_SHADER_CACHE_DIR "${CMAKE_MATCH_1}/.cache/shaders")
	endif()
endif()

# Applied by mono_add_library and mono_add_program, and therefore to first-party
# targets only. target_compile_options land after CMAKE_CXX_FLAGS_<CONFIG> on the
# command line, so the optimisation level chosen here wins over the build type's.
if(MSVC)
	# Unity translation units can exceed COFF's default section count before
	# their source size becomes a useful reason to split the owning module.
	#
	# 4324 says that `alignas` padded a struct, which is what it is there for. 4702
	# finds code that no instance of a template or an inlined call gets to, and the
	# `return 0` after a Luau error that other compilers want to see.
	set(MONO_COMPILE_OPTIONS /W4 /wd4324 /wd4702 /permissive- /bigobj)
	if(MONO_WERROR)
		list(APPEND MONO_COMPILE_OPTIONS /WX)
	endif()
	if(NOT MONO_OPTIMISE)
		list(APPEND MONO_COMPILE_OPTIONS /Od)
	elseif(NOT MONO_OPTIMISE_LEVEL STREQUAL "3")
		# MSVC has no scale to map a level onto: /O2 is its maximum and the
		# build type already supplies it, so anything below the top is /O1.
		list(APPEND MONO_COMPILE_OPTIONS /O1)
	endif()
	# No /O3 exists. /O2 is already MSVC's maximum and the build type supplies
	# it, so the optimised branch below has no MSVC counterpart rather than a
	# missing one.
else()
	set(MONO_COMPILE_OPTIONS -Wall -Wextra -Wpedantic)
	# GCC takes a `.cpp` inside a unity file for a header, and warns that its
	# unnamed-namespace types could differ between files. They cannot.
	if(MONO_UNITY_BUILD AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
		list(APPEND MONO_COMPILE_OPTIONS -Wno-subobject-linkage)
	endif()
	if(MONO_WERROR)
		list(APPEND MONO_COMPILE_OPTIONS -Werror)
	endif()
	if(NOT MONO_OPTIMISE)
		# One section per function, so every call between two functions leaves
		# a relocation in the object. `just dead-code` builds its call graph
		# from those; a call inside one shared `.text` needs none and is
		# invisible. It only reads unoptimised builds, so only they pay for it.
		list(APPEND MONO_COMPILE_OPTIONS -O0 -fno-omit-frame-pointer -ffunction-sections)
	else()
		# -O3, stated here rather than inherited from RelWithDebInfo's -O2.
		#
		# **Measured, and it is not a small difference.** The ECS iteration
		# control runs 100k rows in 38.74 us at -O2 and 16.61 at -O3, and 500k
		# in 196.38 against 85.63 - 2.4x, on the loop this engine spends most of
		# its time in. It was invisible for as long as every measurement was
		# taken at the same level as every other, and it was found sideways,
		# while disproving v0.4's vectorisable-layout item: a twelve-byte
		# component has no padding, so -O3's vectoriser fills every lane, and
		# padding it to sixteen - which that item proposed - puts a dead lane in
		# every vector and made the same loop 2.4x *slower*. The layout was
		# already right; the flag was the thing holding it back.
		#
		# **Why this is safe to turn on here and nowhere else.** -O3 is more
		# aggressive about vectorising and inlining, and the fear worth taking
		# seriously in this repository is floating point: `just determinism`
		# diffs two runs byte for byte and `just replay-check` diffs a replay
		# against the run it replayed, so a reassociated float sum would fail a
		# recipe rather than become a rumour. Both were run against this preset
		# before the flag was committed and both are byte-identical. GCC does
		# not enable -ffast-math or -funsafe-math-optimizations at any -O level,
		# so IEEE semantics are unchanged; the guarantee that moved is none.
		#
		# Note what this does NOT claim: determinism here is same-binary, as
		# ROADMAP.md v0.2 says. Two builds at different optimisation levels are
		# two different binaries and were never promised to agree.
		list(APPEND MONO_COMPILE_OPTIONS -O${MONO_OPTIMISE_LEVEL})

		# Kept below the top level, where the point of the build is a report
		# somebody can act on. -O3 omits it and the argument above is about
		# speed; a level chosen for diagnosis is choosing the other side of
		# that trade.
		if(NOT MONO_OPTIMISE_LEVEL STREQUAL "3")
			list(APPEND MONO_COMPILE_OPTIONS -fno-omit-frame-pointer)
		endif()
	endif()

	# Last, so it overrides the build type's own -g. See MONO_DEBUG_INFO above.
	if(MONO_DEBUG_INFO STREQUAL "line-tables")
		list(APPEND MONO_COMPILE_OPTIONS -g1)
	endif()
endif()

# **NOMINMAX tree-wide, because unity builds make per-file guards meaningless.**
# windows.h defines min and max as function-like macros unless NOMINMAX is set
# before its first include, and under MONO_UNITY_BUILD which file includes
# windows.h first is batch order rather than authorship - parallel's
# ThreadAffinity.cpp carried a correct per-file guard and still failed on MSVC
# whenever Capture.cpp landed in the same concatenated unit ahead of it.
# Applied beside MONO_COMPILE_OPTIONS, so first-party targets only; no
# first-party source uses the raw macros.
#
# Windows 10 is the oldest one the engine runs on, and asio takes Windows 7 when
# nobody says. The C library's `getenv` and `sscanf` are used with care and have no
# portable `_s` twin, so MSVC need not advise one.
if(WIN32)
	set(MONO_COMPILE_DEFINITIONS
		NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 _CRT_SECURE_NO_WARNINGS)
endif()

# The compiler cache, if there is one.
#
# **The largest single build-time win available, measured rather than assumed.**
# A clean build of the `dev` preset against an empty cache is 3508 CPU-seconds;
# the same build in the same directory against a warm one is **197**, on 1894 of
# 1894 direct hits. **A factor of eighteen**, for a tool nobody has to think
# about again. Wall clock fell from 186 s to 21.5 s across those runs, but the
# machine was differently loaded and CPU-seconds is the figure that does not
# depend on that. `docs/retired/ARCH_REVIEW.md` §E carries the rest.
#
# **Set before the first `add_subdirectory` on purpose.** A compiler launcher is
# read when a target is created, so a line further down would cover the engine
# and miss the vendor tree - which is 2373 of 4206 CPU-seconds and therefore
# most of what a cache is for.
#
# **`CCACHE_SLOPPINESS`, because otherwise a sixth of the build is skipped
# silently.** SDL and glslang both call `target_precompile_headers` in their own
# CMake, and ccache refuses to cache a compile that uses one unless sloppiness
# says it may - 331 of 1896 calls, reported as "Could not use precompiled
# header" and easy to never notice. Setting it took the uncacheable count to
# zero and a warm build from 310 CPU-seconds to 197, and all 43 suites pass on a
# build where every object came out of the cache.
#
# `time_macros` is the half of that setting worth justifying, and it is safe
# here for a checkable reason: no `__DATE__` or `__TIME__` appears anywhere in
# this repository, first-party or in the vendored sources of the two targets
# that carry a PCH. There is no timestamp to go stale.
#
# `CCACHE_BASEDIR` is the source directory, so that one preset's objects are
# another's cache hits. ccache hashes the working directory by default, and
# every preset builds in a directory of its own - without this, six presets
# store the same vendor translation unit six times and a capped cache spends
# itself evicting entries another preset is about to ask for again.
# `-ffile-prefix-map=<source root>=.` makes objects hold no absolute path, so a
# hit restored into another checkout (an agent worktree, a second clone) carries
# correct relative DWARF and `__FILE__` paths. Debuggers resolve them from the
# repository root. This lets every checkout share one cache instead of each
# storing a full build of its own and evicting the others.
#
# `CCACHE_NOHASHDIR=true` beside it, because relativising is not the same as
# ignoring: the working directory still enters the hash as a relative path,
# and every preset builds in a directory of its own. Without this, two presets
# in one checkout miss each other on every translation unit.
# The two exceptions keep missing honestly: a preset-specific
# generated `-I` dir names a different directory, and GCC writes
# nondeterministic bytes into every `.gch`, so precompiled-header users never
# share across presets whatever is set here.
#
# `CCACHE_DEPEND=true` keeps a cache miss out of the preprocessor. Without it,
# ccache runs `cc1plus -E -fpch-preprocess` on a PCH-backed source. One physics
# object grew that process past 66 GiB RSS before it was stopped. Ninja already
# requests dependency files with `-MD`, which is what depend mode hashes.
# Direct hits still work; a miss compiles once instead of expanding the PCH.
#
# CompilerCache.cmake compiles a GCC .gch without the cache and writes a digest of
# its headers to `<name>.gch.sum`. `CCACHE_PCH_EXTSUM=true` makes ccache hash that
# file instead of the .gch, whose bytes differ on every compile, so objects keep
# their entries when a .gch is rebuilt and share them with other checkouts.
#
# Passed through the compiler launcher rather than left to each developer's
# `ccache.conf`, so the setting travels with the build. A machine-local config
# would make the cache behave differently depending on who ran it, which is the
# third category of rule `AGENTS.md` rule 6 refuses to allow. `sccache` reads no
# such variable and is wrapped plainly.
#
# **Absent is not an error.** Nobody should have to install a tool to build this
# repository, and a configure that failed on a missing cache would be a worse
# trade than a slower build. But absence is *reported*, because a cache that
# quietly stopped being used is indistinguishable from one that never was - the
# same argument `just typecheck` makes about a check that passes by having
# nothing to do.
option(MONO_CCACHE "Use ccache or sccache when one is installed" ON)

# MSVC's default `/Zi` writes compiler state into a shared program database,
# which cannot be restored as one independent cached compilation. `/Z7` keeps
# the same debugging information in each object; the linker still produces the
# packaged PDB. Replace the build-type default for every target, including the
# vendor tree where most cold-build time is spent.
if(MSVC AND MONO_CCACHE)
	foreach(flagVariable
		CMAKE_C_FLAGS_DEBUG CMAKE_CXX_FLAGS_DEBUG
		CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_CXX_FLAGS_RELWITHDEBINFO)
		string(REPLACE "/Zi" "/Z7" ${flagVariable} "${${flagVariable}}")
	endforeach()
endif()

# GCC collects its own garbage as it compiles, first at a 128 MiB heap and then
# each time the heap doubles. Starting at 512 MiB and tripling skips most of those
# passes: 160 first-party objects took 463 CPU-seconds instead of 542, for objects
# of the same size, a 6 MiB higher median and a 200 MiB higher peak per compiler.
# Set before the vendor tree, which is most of a cold build.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
	add_compile_options(
		"$<$<COMPILE_LANGUAGE:C,CXX>:--param=ggc-min-heapsize=524288>"
		"$<$<COMPILE_LANGUAGE:C,CXX>:--param=ggc-min-expand=200>")
endif()

if(MONO_CCACHE)
	# **`NO_CACHE`, and this is the line that stops the whole feature from being
	# a trap.** `find_program` normally writes its answer into `CMakeCache.txt`
	# and never looks again, so the obvious sequence - clone, build, read the
	# message below saying to install ccache, install it, build again - would
	# hand back the cached "not found" and no speedup, with nothing to say why.
	# Re-running the search each configure costs a PATH walk on a step that
	# takes about a second, which is not a price worth a failure mode nobody
	# could diagnose.
	find_program(MONO_COMPILER_CACHE NAMES ccache sccache NO_CACHE)
	if(MONO_COMPILER_CACHE)
		get_filename_component(MONO_COMPILER_CACHE_NAME "${MONO_COMPILER_CACHE}" NAME_WE)
		if(MONO_COMPILER_CACHE_NAME STREQUAL "ccache")
			set(MONO_CACHE_LAUNCHER
				"${CMAKE_COMMAND}" -P "${CMAKE_SOURCE_DIR}/mono.build/CompilerCache.cmake"
				"${MONO_COMPILER_CACHE}" "${CMAKE_SOURCE_DIR}" --)
			# Strip the checkout path from objects so checkouts share cache entries.
			if(NOT MSVC AND NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
				add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.")
			endif()
			# Clang embeds input mtimes in PCH files unless told otherwise, so a
			# fresh checkout misses ccache even when every header has the same bytes.
			foreach(language IN ITEMS C CXX)
				if(NOT MSVC AND
				   NOT CMAKE_${language}_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" AND
				   CMAKE_${language}_COMPILER_ID MATCHES "^(Clang|AppleClang)$")
					list(APPEND CMAKE_${language}_COMPILE_OPTIONS_CREATE_PCH
						-Xclang -fno-pch-timestamp)
				endif()
			endforeach()
			# **No per-target precompiled headers under GCC: its PCH defeats the cache.**
			# Two identical compiles of one `.gch` differ in content (ASLR or not), and
			# every source using it hashes those bytes. Each time a PCH is compiled
			# rather than restored, every object in its target misses and is stored again,
			# about 90 MB of `.gch` per target included. PCH entries are only touched when
			# the PCH itself rebuilds, so LRU evicts them first and the next rebuild misses:
			# the cache fills itself. `mono.tools/cachemiss` shows it as `pch_hash`.
			# Set before the vendor tree, so glslang's and SDL's own PCHs go too. The two
			# shared .gch files escape both costs: CompilerCache.cmake keeps them out of
			# the cache and gives ccache a stable digest to hash in place of their bytes.
			if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
				set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
			endif()
		else()
			set(MONO_CACHE_LAUNCHER "${MONO_COMPILER_CACHE}")
		endif()

		set(CMAKE_C_COMPILER_LAUNCHER   ${MONO_CACHE_LAUNCHER})
		set(CMAKE_CXX_COMPILER_LAUNCHER ${MONO_CACHE_LAUNCHER})
		message(STATUS "compiler cache: ${MONO_COMPILER_CACHE}")

		# Runs before any compile: evicts entries unused for 48 hours (once an hour, and
		# only from a cache that is filling up), then fails the build when ccache is nearly full.
		# The dependencies are added at the end of this file, once every target
		# exists. See mono.build/CompilerCacheGuard.cmake.
		if(MONO_COMPILER_CACHE_NAME STREQUAL "ccache")
			add_custom_target(mono_ccache_guard
				COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_SOURCE_DIR}/mono.build/CompilerCacheGuard.cmake"
					"${MONO_COMPILER_CACHE}"
				COMMENT "Checking ccache has room"
				VERBATIM)
		endif()
	else()
		# Named rather than hinted at, because "install ccache" is not obvious
		# to somebody who has never seen a build take three minutes without one.
		message(STATUS
			"compiler cache: none found. `sudo apt install ccache` (or `brew install ccache`) "
			"turns a 3508 CPU-second clean build into 197. Re-run the configure afterwards and "
			"it is picked up; no need to delete anything. Configure with -DMONO_CCACHE=OFF to "
			"stop asking.")
	endif()
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/mono.build")

# Concurrent builds of one tree corrupt Ninja's deps log; see the module.
include(NinjaLock)

# Without it a Windows program needs the Visual C++ runtime installed. Before any target,
# and for the vendored projects too: one process cannot hold objects of both kinds.
option(MONO_STATIC_CRT "Link the MSVC runtime into every program" ${MONO_SINGLE_FILE})
if(NOT MSVC)
	set(MONO_STATIC_CRT OFF)
endif()
if(MONO_STATIC_CRT)
	set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(MonoVendor)

# Apply link choices after vendor targets exist, before first-party targets do.
include(MonoLinker)
mono_vendor_compress_debug(glslc_exe)
include(MonoVendorThin)
mono_vendor_thin(SPIRV-Tools-opt)
mono_vendor_thin(SPIRV-Tools-static)
mono_vendor_thin(glslang)
mono_vendor_thin(spirv-cross-core)
mono_vendor_thin(spirv-cross-glsl)
mono_vendor_thin(spirv-cross-msl)
mono_vendor_thin(Luau.Analysis)
mono_vendor_thin(Luau.Ast)
mono_vendor_thin(Luau.Bytecode)
mono_vendor_thin(Luau.Compiler)
mono_vendor_thin(Luau.VM)
mono_vendor_thin(harfbuzz)
mono_vendor_thin(vendor_imgui_core)
mono_vendor_thin(vendor_imgui)
mono_vendor_thin(spdlog)
mono_vendor_thin(rbxl_zstd)
mono_vendor_thin(cryptopp)
mono_vendor_thin(rbxl)
mono_vendor_thin(Catch2)
include(MonoObjectDebug)
list(APPEND MONO_COMPILE_OPTIONS ${MONO_OBJECT_DEBUG_OPTIONS})
mono_vendor_object_debug(SPIRV-Tools-opt)
mono_vendor_object_debug(SPIRV-Tools-static)
mono_vendor_object_debug(glslang)
mono_vendor_object_debug(Luau.Analysis)
mono_vendor_object_debug(cryptopp)
mono_vendor_object_debug(rbxl)
mono_vendor_object_debug(Catch2)

# After MonoVendor, so that glslc_exe exists to be named. Only the presentation
# modules own GLSL, so a server-only configure needs no shader compiler at all.
#
# MONO_GLSLC_DEPENDS is what makes a shader rebuild when the compiler it was
# built with changes. Without it, bumping shaderc leaves every .spv stale.
set(MONO_GLSLC_DEPENDS "")
if(MONO_BUILD_CLIENT AND NOT EMSCRIPTEN)
	if(MONO_VENDORED_GLSLC)
		set(MONO_GLSLC "$<TARGET_FILE:glslc_exe>")
		# Shader steps depend on the compiler's hash rather than its binary, so
		# each one reads the hash instead of computing it. See
		# mono.build/ShaderCompilerIdentity.cmake.
		set(MONO_GLSLC_ID "${CMAKE_BINARY_DIR}/glslc.sha256")
		add_custom_command(
			OUTPUT "${MONO_GLSLC_ID}"
			COMMAND "${CMAKE_COMMAND}" "-DMONO_SHADER_COMPILER=${MONO_GLSLC}"
				"-DMONO_SHADER_COMPILER_ID=${MONO_GLSLC_ID}"
				-P "${CMAKE_SOURCE_DIR}/mono.build/ShaderCompilerIdentity.cmake"
			DEPENDS glslc_exe "${CMAKE_SOURCE_DIR}/mono.build/ShaderCompilerIdentity.cmake"
			COMMENT "Hashing glslc"
			VERBATIM)
		add_custom_target(glslc_identity DEPENDS "${MONO_GLSLC_ID}")
		set(MONO_GLSLC_DEPENDS glslc_identity "${MONO_GLSLC_ID}")
	else()
		find_program(MONO_GLSLC glslc REQUIRED
			DOC "GLSL to SPIR-V compiler, from shaderc")
	endif()

	# A warning rather than a refusal: whoever configures a client on Darwin is
	# the only source of the answers docs/DEFERRED.md D00001 still needs.
	if(APPLE)
		message(WARNING
			"macOS builds link, but nobody has reported a client running there.\n"
			"  The renderer uses Vulkan through MoltenVK. `just weather-metal` checks "
			"the generated MSL and the GPU weather cases on this machine.\n"
			"  docs/DEFERRED.md D00001 is the entry. Say what happened, either way.")
	endif()
endif()
include(MonoLibrary)
include(Bundle)

if(MONO_BUILD_TESTS)
	enable_testing()
endif()

# The suite registry, and the two mains over it. `testmain` is behind the tests
# option; the registry itself is not, because a benchmark binary declares suites
# the same way and is discovered by the same listing.
if(MONO_BUILD_TESTS OR MONO_BUILD_BENCH)
	add_subdirectory(mono.build/testmain)
	# Tests need it too: `bench_selection_fixture` is a small real benchmark binary.
	add_subdirectory(mono.build/benchmain)
endif()

# The engine is libraries and never a product. Programs are thin mains over
# them, and each mono.X folder carries its own tests/ - there is no central
# test directory.
add_subdirectory(mono.engine)

# The suites of `physics` and `deform`. They live beside the cloth lab so that
# simulation work has one home, and every preset with tests still builds them.
# Only `suites/`: the lab itself is a project of its own (its CMakeLists.txt).
if(MONO_BUILD_TESTS OR MONO_BUILD_BENCH)
	add_subdirectory(mono.complexsims/suites)
endif()

# Finding a peer, and being findable. Above `Engine::net` and below every
# program: the client, the server, the studio and the content origin all import
# it, and none of them is a layer of the engine - which is why it is a member
# beside them rather than a module inside `mono.engine`.
#
# Unconditional, like `mono.engine`. It is `shared` tier and links `core`, `net`
# and Crypto++, so a `server` or `cdn` preset pays a static library holding a
# socket and an HMAC and nothing that wants a window.
if(NOT MONO_SIMS_ONLY)
	add_subdirectory(mono.network)
endif()

# What a person's Discord profile says while an Atomic program is running. Above
# `Engine::core` and below every program: the studio, the client, the server and
# the content origin each own one, and none of them is a layer of the engine -
# which is why it is a member beside them rather than a module inside
# `mono.engine`.
#
# Unconditional, for `mono.network`'s reason. It is `shared` tier and links
# `core` and a header-only JSON parser, so a `server` or `cdn` preset pays a
# static library holding a unix socket and a string formatter and nothing that
# wants a window.
if(NOT MONO_SIMS_ONLY)
	add_subdirectory(mono.discord)
endif()

if(MONO_BUILD_CLIENT)
	add_subdirectory(mono.client)
endif()

if(MONO_BUILD_SERVER)
	add_subdirectory(mono.server)
endif()

# Both halves of replication in one process, with `net` cut out of the middle.
# A diagnostic product: it needs the client's draw seam and the server's world,
# so it configures only where both exist. Under the `server` preset there is no
# client to link and this is absent rather than stubbed.
if(MONO_BUILD_CLIENT AND MONO_BUILD_SERVER)
	add_subdirectory(mono.unified_tests)

	# The editor. Needs the renderer to draw with and the server library to host
	# with, so like the harness above it configures only where both exist -
	# under the `server` preset there is nothing here to build.
	add_subdirectory(mono.studio)
endif()

# The front door. `MONO_BUILD_CLIENT` alone, and outside the block above on
# purpose: it links a renderer and Dear ImGui but neither the client library nor
# the server one, so it needs a graphics stack and nothing else. A tree with a
# client and no server still gets a launcher - with the Host mode greyed out and
# saying why, which is what `Descriptions::Failure` is for.
if(MONO_BUILD_CLIENT AND NOT EMSCRIPTEN)
	add_subdirectory(mono.launcher)
	add_subdirectory(mono.installer)
endif()

# The content origin. `shared` tier rather than `server`, so the tier rule
# itself - not a guard here - is what keeps a graphics stack off its link line.
#
# The server links this library for an attached origin, and the client-gated
# contentimport tool links it to publish assets. MONO_BUILD_CDN controls the
# executable separately, so neither configuration needs to stage that program.
if((MONO_BUILD_CDN OR MONO_BUILD_SERVER OR MONO_BUILD_CLIENT) AND NOT EMSCRIPTEN)
	add_subdirectory(mono.cdn)
endif()

# The test runner and the architecture check. Built always, not only under
# MONO_BUILD_TESTS: the runner is a tool, and `just test` needs it to exist.
if(EMSCRIPTEN)
	# The page around the client. The tools run on this machine, so a native build makes them.
	add_subdirectory(mono.browserclient)
elseif(NOT MONO_SIMS_ONLY)
	add_subdirectory(mono.tools)
endif()

# Every target now exists, so the tier rule can be checked across the whole
# graph rather than only against what had been declared at each point.
mono_check_all_tiers()

# And so the shader stage can be compared with the modules that still own
# shaders. Here rather than in `mono_add_library` because the case it catches is
# a module that owns *none* - which is a module `_mono_add_shaders` returns early
# for and therefore never revisits.
mono_prune_shader_stage()

# Every module and program has said by now what goes inside the shipped ones.
mono_finish_bundle()

# Hand the two shared precompiled headers to every target that can use one.
mono_share_precompiled_headers()

# The checked-in expectation mono.tools/architecture/ compares against.
mono_write_target_graph("${CMAKE_BINARY_DIR}/target-graph.json")

message(STATUS "")
message(STATUS "atomic ${PROJECT_VERSION}")
message(STATUS "  stage      ${MONO_STAGE_ROOT}")
message(STATUS "  programs   client=${MONO_BUILD_CLIENT} server=${MONO_BUILD_SERVER} cdn=${MONO_BUILD_CDN}")
message(STATUS "  tracy      ${MONO_TRACY}")
message(STATUS "  tests      ${MONO_BUILD_TESTS}")
message(STATUS "  benchmarks ${MONO_BUILD_BENCH}")
if(MONO_OPTIMISE)
	message(STATUS "  optimised  ON (-O${MONO_OPTIMISE_LEVEL})")
else()
	message(STATUS "  optimised  OFF")
endif()
message(STATUS "  debuginfo  ${MONO_DEBUG_INFO}")
if(MONO_UNITY_BUILD)
	message(STATUS "  headers    unity build, ${MONO_UNITY_BATCH} sources per unit")
elseif(MONO_SHARED_PCH)
	message(STATUS "  headers    precompiled, shared by every target")
elseif(MONO_PCH AND CMAKE_DISABLE_PRECOMPILE_HEADERS)
	message(STATUS "  headers    once per source file (GCC PCH defeats ccache)")
elseif(MONO_PCH)
	message(STATUS "  headers    precompiled")
else()
	message(STATUS "  headers    once per source file")
endif()
message(STATUS "")

# Every compiled target waits for the ccache check, vendored ones included.
if(TARGET mono_ccache_guard)
	function(mono_guard_compiles directory)
		get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
		foreach(target IN LISTS targets)
			get_target_property(type ${target} TYPE)
			if(type MATCHES "^(STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY|EXECUTABLE)$")
				get_target_property(imported ${target} IMPORTED)
				if(NOT imported)
					add_dependencies(${target} mono_ccache_guard)
				endif()
			endif()
		endforeach()
		get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
		foreach(child IN LISTS children)
			mono_guard_compiles("${child}")
		endforeach()
	endfunction()
	mono_guard_compiles("${CMAKE_SOURCE_DIR}")
endif()
