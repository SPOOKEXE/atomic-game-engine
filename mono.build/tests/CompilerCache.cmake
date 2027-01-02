# Exercise Clang and GCC PCH regeneration through the real launcher and isolated caches.
if(DEFINED MONO_CACHE_ARGUMENT_PROBE)
	file(WRITE "${MONO_CACHE_ARGUMENT_PROBE}" "")
	set(recording FALSE)
	math(EXPR lastArgument "${CMAKE_ARGC} - 1")
	foreach(index RANGE 0 ${lastArgument})
		set(argument "${CMAKE_ARGV${index}}")
		if(recording)
			string(LENGTH "${argument}" length)
			file(APPEND "${MONO_CACHE_ARGUMENT_PROBE}" "${length}:${argument}\n")
		elseif(argument STREQUAL "--")
			set(recording TRUE)
		endif()
	endforeach()
	return()
endif()

find_program(cache NAMES ccache)
if(NOT cache)
	message(STATUS "compiler-cache-check: fixtures skipped (requires ccache)")
	return()
endif()
if(NOT DEFINED MONO_TEST_ROOT)
	message(FATAL_ERROR "Set MONO_TEST_ROOT to a directory under the selected build tree")
endif()

get_filename_component(sourceRoot "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
get_filename_component(testRoot "${MONO_TEST_ROOT}/compiler-cache-test" ABSOLUTE)
file(MAKE_DIRECTORY "${testRoot}/path with spaces")

# The launcher must retain argument boundaries.
execute_process(
	COMMAND "${CMAKE_COMMAND}" -P "${sourceRoot}/mono.build/CompilerCache.cmake"
		"${CMAKE_COMMAND}" "${sourceRoot}" --
		"-DMONO_CACHE_ARGUMENT_PROBE=${testRoot}/arguments.txt"
		-P "${CMAKE_CURRENT_LIST_FILE}" --
		"one\\" "two" "[first" "second]" "a;b" "a\"b" "\${literal}" ""
	RESULT_VARIABLE argumentStatus)
file(READ "${testRoot}/arguments.txt" arguments)
set(expectedArguments "4:one\\\n3:two\n6:[first\n7:second]\n3:a;b\n3:a\"b\n10:\${literal}\n0:\n")
if(NOT argumentStatus STREQUAL "0" OR NOT arguments STREQUAL expectedArguments)
	message(FATAL_ERROR "Launcher changed arguments:\n${arguments}")
endif()

# Clang PCH bytes must survive a checkout that changes only header mtimes.
# A real same-size content edit must still invalidate the PCH and reach the consumer.
function(check_clang_pch compiler standard suffix pchLanguage assertion)
	set(clangRoot "${testRoot}/clang-${suffix}")
	file(MAKE_DIRECTORY "${clangRoot}/path with spaces")
	file(REMOVE_RECURSE "${clangRoot}/cache")
	set(ENV{CCACHE_DIR} "${clangRoot}/cache")
	set(ENV{CCACHE_STATSLOG} "${clangRoot}/stats.log")
	set(header "${clangRoot}/path with spaces/Probe.${suffix}")
	set(pch "${clangRoot}/Probe.pch")
	if(suffix STREQUAL "hpp")
		set(source "${clangRoot}/Probe.cpp")
	else()
		set(source "${clangRoot}/Probe.c")
	endif()
	set(pchSource "${clangRoot}/PchInput.${suffix}")
	set(object "${clangRoot}/Probe.o")
	file(WRITE "${header}" "#define CACHE_VALUE 1\n")
	file(WRITE "${source}" "${assertion}(CACHE_VALUE == 1, \"changed header reached consumer\");\n")
	file(WRITE "${pchSource}" "/* Header is supplied with -include. */\n")
	file(REMOVE "$ENV{CCACHE_STATSLOG}")
	# ccache rejects inputs newer than its invocation on coarse filesystems.
	execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)

	function(compile_clang output input)
		execute_process(
			COMMAND "${CMAKE_COMMAND}" -P "${sourceRoot}/mono.build/CompilerCache.cmake"
				"${cache}" "${sourceRoot}" -- "${compiler}" "-std=${standard}" ${ARGN}
				-MD -MF "${clangRoot}/Probe.d" -o "${output}" -c "${input}"
			RESULT_VARIABLE compileStatus OUTPUT_VARIABLE standardOutput ERROR_VARIABLE standardError)
		if(NOT compileStatus STREQUAL "0")
			message(FATAL_ERROR "Clang ${suffix} compile failed: ${standardOutput}${standardError}")
		endif()
	endfunction()

	compile_clang("${pch}" "${pchSource}"
		-Xclang -fno-pch-timestamp -Xclang -emit-pch
		-Xclang -include -Xclang "${header}" -x "${pchLanguage}")
	compile_clang("${object}" "${source}"
		-Xclang -include-pch -Xclang "${pch}" -Xclang -include -Xclang "${header}")
	file(SHA256 "${pch}" firstPch)
	file(READ "$ENV{CCACHE_STATSLOG}" stats)
	string(REGEX MATCHALL "\ncache_miss\n" misses "${stats}")
	list(LENGTH misses missCount)
	if(missCount LESS 2)
		message(FATAL_ERROR "Expected cold Clang ${suffix} PCH and consumer misses:\n${stats}")
	endif()

	execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
	file(TOUCH "${header}")
	execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
	file(REMOVE "${pch}" "${object}")
	compile_clang("${pch}" "${pchSource}"
		-Xclang -fno-pch-timestamp -Xclang -emit-pch
		-Xclang -include -Xclang "${header}" -x "${pchLanguage}")
	compile_clang("${object}" "${source}"
		-Xclang -include-pch -Xclang "${pch}" -Xclang -include -Xclang "${header}")
	file(SHA256 "${pch}" restoredPch)
	file(READ "$ENV{CCACHE_STATSLOG}" stats)
	string(REGEX MATCHALL "\ndirect_cache_hit\n" hits "${stats}")
	list(LENGTH hits hitCount)
	if(NOT firstPch STREQUAL restoredPch OR hitCount LESS 2)
		message(FATAL_ERROR "Expected unchanged Clang ${suffix} PCH and two direct hits:\n${stats}")
	endif()

	execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
	file(WRITE "${header}" "#define CACHE_VALUE 2\n")
	file(REMOVE "${pch}" "${object}")
	execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
	compile_clang("${pch}" "${pchSource}"
		-Xclang -fno-pch-timestamp -Xclang -emit-pch
		-Xclang -include -Xclang "${header}" -x "${pchLanguage}")
	file(READ "$ENV{CCACHE_STATSLOG}" stats)
	string(REGEX MATCHALL "\ncache_miss\n" misses "${stats}")
	list(LENGTH misses missCount)
	if(missCount LESS 3)
		message(FATAL_ERROR "Expected Clang ${suffix} PCH recompilation after a header edit:\n${stats}")
	endif()
	execute_process(
		COMMAND "${CMAKE_COMMAND}" -P "${sourceRoot}/mono.build/CompilerCache.cmake"
			"${cache}" "${sourceRoot}" -- "${compiler}" "-std=${standard}"
			-Xclang -include-pch -Xclang "${pch}" -Xclang -include -Xclang "${header}"
			-MD -MF "${clangRoot}/Probe.d" -o "${object}" -c "${source}"
		RESULT_VARIABLE failure OUTPUT_VARIABLE standardOutput ERROR_VARIABLE standardError)
	if(failure STREQUAL "0" OR NOT standardError MATCHES "changed header reached consumer")
		message(FATAL_ERROR "Clang ${suffix} hid a header edit: ${standardOutput}${standardError}")
	endif()
	message(STATUS "compiler-cache-check: Clang ${suffix} PCH mtime hits and header edits verified")
endfunction()

find_program(clangCpp NAMES clang++-21 clang++-20 clang++-19 clang++)
find_program(clangC NAMES clang-21 clang-20 clang-19 clang)
if(clangCpp)
	check_clang_pch("${clangCpp}" c++20 hpp c++-header static_assert)
else()
	message(STATUS "compiler-cache-check: Clang C++ fixture skipped (clang++ unavailable)")
endif()
if(clangC)
	check_clang_pch("${clangC}" c17 h c-header _Static_assert)
else()
	message(STATUS "compiler-cache-check: Clang C fixture skipped (clang unavailable)")
endif()

if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
	message(STATUS "compiler-cache-check: GCC/Linux fixture skipped on this platform")
	return()
endif()
find_program(compiler NAMES g++)
if(NOT compiler)
	message(STATUS "compiler-cache-check: GCC fixture skipped (g++ unavailable)")
	return()
endif()

# A program carries the files it was last packed with, also when its object was compiled before
# through the cache: `.incbin` names an archive that no dependency file mentions.
find_program(ninja NAMES ninja)
if(ninja)
	set(bundleRoot "${testRoot}/bundle")
	file(REMOVE_RECURSE "${bundleRoot}")
	set(ENV{CCACHE_DIR} "${bundleRoot}/cache")
	set(ENV{CCACHE_STATSLOG} "${bundleRoot}/stats.log")
	foreach(notice IN ITEMS LICENSE docs/THIRD_PARTY_NOTICES.md mono.vendor/THIRD_PARTY_NOTICES.md)
		file(WRITE "${bundleRoot}/${notice}" "")
	endforeach()
	file(WRITE "${bundleRoot}/main.cpp" "#include <cstdio>
extern \"C\" const char atomic_bundle_files[], atomic_bundle_files_end[];
int main() { std::fwrite(atomic_bundle_files, 1, size_t(atomic_bundle_files_end - atomic_bundle_files), stdout); }\n")
	file(WRITE "${bundleRoot}/CMakeLists.txt" "cmake_minimum_required(VERSION 3.24)
project(Probe CXX)
set(MONO_SINGLE_FILE ON)
set(CMAKE_CXX_COMPILER_LAUNCHER \"${CMAKE_COMMAND}\" -P \"${sourceRoot}/mono.build/CompilerCache.cmake\"
	\"${cache}\" \"${bundleRoot}\" --)
include(\"${sourceRoot}/mono.build/Bundle.cmake\")
add_executable(probe main.cpp)
mono_bundle_file(\"${bundleRoot}/shader.frag\" shaders/shader.frag)
mono_bundle_program(probe)
mono_finish_bundle()\n")
	foreach(content IN ITEMS first second)
		file(WRITE "${bundleRoot}/shader.frag" "${content}\n")
		execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
		execute_process(COMMAND "${CMAKE_COMMAND}" -G Ninja "-DCMAKE_MAKE_PROGRAM=${ninja}"
			"-DCMAKE_CXX_COMPILER=${compiler}" -S "${bundleRoot}" -B "${bundleRoot}/build"
			OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
		execute_process(COMMAND "${ninja}" -C "${bundleRoot}/build" OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
		execute_process(COMMAND "${bundleRoot}/build/probe" OUTPUT_FILE "${bundleRoot}/carried.zip"
			COMMAND_ERROR_IS_FATAL ANY)
		file(SHA256 "${bundleRoot}/carried.zip" carried)
		file(SHA256 "${bundleRoot}/build/bundle/files.zip" packed)
		if(NOT carried STREQUAL packed)
			message(FATAL_ERROR "A program kept the files of an earlier build: the cache gave back its old object")
		endif()
	endforeach()
	message(STATUS "compiler-cache-check: a changed file reaches the program that carries it")
endif()

# No PCH: identical sources in two checkouts share one entry, because
# `-ffile-prefix-map` (as CMakeLists.txt passes it) leaves no absolute path in
# the object. Two presets in one checkout share it too.
set(scopeRoot "${testRoot}/workspace-scope")
file(REMOVE_RECURSE "${scopeRoot}")
foreach(workspace IN ITEMS checkout-a checkout-b)
	file(MAKE_DIRECTORY "${scopeRoot}/${workspace}/preset-one" "${scopeRoot}/${workspace}/preset-two")
	file(WRITE "${scopeRoot}/${workspace}/Probe.cpp"
		"struct Payload { int Value; };\nint Value() { Payload payload{41}; return payload.Value; }\n")
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
set(ENV{CCACHE_DIR} "${scopeRoot}/cache")
set(ENV{CCACHE_STATSLOG} "${scopeRoot}/stats.log")
function(compile_workspace workspace preset)
	execute_process(COMMAND "${CMAKE_COMMAND}" -P "${sourceRoot}/mono.build/CompilerCache.cmake"
		"${cache}" "${scopeRoot}/${workspace}" -- "${compiler}"
		"-ffile-prefix-map=${scopeRoot}/${workspace}=." -g -O0 -MD -MF Probe.d -o Probe.o
		-c "${scopeRoot}/${workspace}/Probe.cpp"
		WORKING_DIRECTORY "${scopeRoot}/${workspace}/${preset}"
		RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
	if(NOT status STREQUAL "0")
		message(FATAL_ERROR "Workspace compile failed: ${output}${error}")
	endif()
endfunction()
compile_workspace(checkout-a preset-one)
compile_workspace(checkout-b preset-one)
compile_workspace(checkout-a preset-two)
file(READ "$ENV{CCACHE_STATSLOG}" scopeStats)
string(REGEX MATCHALL "\ncache_miss\n" scopeMisses "${scopeStats}")
list(LENGTH scopeMisses scopeMissCount)
if(NOT scopeMissCount EQUAL 1)
	message(FATAL_ERROR "Checkouts or presets did not share one cache entry:\n${scopeStats}")
endif()
find_program(scopeReadelf NAMES readelf llvm-readelf)
if(scopeReadelf)
	execute_process(COMMAND "${scopeReadelf}" --debug-dump=info
		"${scopeRoot}/checkout-b/preset-one/Probe.o"
		RESULT_VARIABLE status OUTPUT_VARIABLE debugInfo ERROR_VARIABLE error)
	if(NOT status STREQUAL "0" OR debugInfo MATCHES "checkout-a" OR debugInfo MATCHES "checkout-b")
		message(FATAL_ERROR "Debug information names an absolute checkout path:\n${debugInfo}${error}")
	endif()
endif()
message(STATUS "compiler-cache-check: cross-checkout and cross-preset sharing and relative debug paths verified")

# A superseded entry goes only when nobody else has read it. checkout-a stored
# the shared object and checkout-b hit it, so an edit in either must leave it;
# the edited object has one reader, so a second edit removes it.
function(edit_workspace workspace value)
	file(WRITE "${scopeRoot}/${workspace}/Probe.cpp" "int Value() { return ${value}; }\n")
	execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
	compile_workspace(${workspace} preset-one)
endfunction()
function(entry_of object variable)
	file(STRINGS "${object}.ccache-key" key)
	string(REGEX REPLACE "^(.)(.)(.*)$" "${scopeRoot}/cache/\\1/\\2/\\3" entry "${key}")
	set(${variable} "${entry}" PARENT_SCOPE)
endfunction()
set(objectA "${scopeRoot}/checkout-a/preset-one/Probe.o")
set(objectB "${scopeRoot}/checkout-b/preset-one/Probe.o")
entry_of("${objectA}" sharedEntry)
if(NOT EXISTS "${sharedEntry}")
	message(FATAL_ERROR "The launcher recorded no entry for the object it stored: ${sharedEntry}")
endif()
if(EXISTS "${objectB}.ccache-key")
	message(FATAL_ERROR "A cache hit claimed an entry another checkout stored")
endif()
edit_workspace(checkout-b 42)
edit_workspace(checkout-a 43)
if(NOT EXISTS "${sharedEntry}")
	message(FATAL_ERROR "An edit deleted a cache entry another checkout uses")
endif()
entry_of("${objectA}" privateEntry)
edit_workspace(checkout-a 44)
if(EXISTS "${privateEntry}")
	message(FATAL_ERROR "A superseded entry with one reader was kept")
endif()
message(STATUS "compiler-cache-check: shared entries survive edits, private ones are removed")

# A nearly full cache gives up older entries before it stops the build. The
# stand-in answers with a size that drops once entries of the age named in
# `frees` go, and records what it was asked to evict.
set(guardRoot "${testRoot}/guard")
file(REMOVE_RECURSE "${guardRoot}")
file(MAKE_DIRECTORY "${guardRoot}")
file(WRITE "${guardRoot}/ccache" [=[#!/bin/sh
here=$(dirname "$0")
if [ "$1" = --evict-older-than ]; then
	echo "$2" >> "$here/evicted"
	exit 0
fi
size=$(cat "$here/size")
grep -qsx "$(cat "$here/frees")" "$here/evicted" && size=80
printf 'cache_size_kibibyte\t%s\nmax_cache_size_kibibyte\t100\n' "$size"
]=])
file(CHMOD "${guardRoot}/ccache" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
function(check_guard size frees passes expectedAges)
	file(WRITE "${guardRoot}/size" "${size}\n")
	file(WRITE "${guardRoot}/frees" "${frees}\n")
	file(REMOVE "${guardRoot}/evicted" "${guardRoot}/ccache-evicted.stamp")
	unset(ENV{MONO_CCACHE_FULL_OK})
	execute_process(COMMAND "${CMAKE_COMMAND}" -P "${sourceRoot}/mono.build/CompilerCacheGuard.cmake"
		"${guardRoot}/ccache" WORKING_DIRECTORY "${guardRoot}"
		RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
	set(ages "")
	if(EXISTS "${guardRoot}/evicted")
		file(STRINGS "${guardRoot}/evicted" ages)
	endif()
	set(passed OFF)
	if(status STREQUAL "0")
		set(passed ON)
	endif()
	if(passed STREQUAL passes AND ages STREQUAL expectedAges)
		return()
	endif()
	message(FATAL_ERROR "Guard with ${frees}: status ${status}, evicted '${ages}': ${output}${error}")
endfunction()
check_guard(40 never ON "")
check_guard(99 48h ON "48h")
check_guard(99 12h ON "48h;24h;12h")
check_guard(99 never OFF "48h;24h;12h;6h")
message(STATUS "compiler-cache-check: the guard keeps all while there is room, and evicts by age before it stops a build")

set(ENV{CCACHE_DIR} "${testRoot}/cache")
set(ENV{CCACHE_STATSLOG} "${testRoot}/stats.log")
# What an earlier run of this check kept would be counted as a hit of this one.
file(REMOVE_RECURSE "$ENV{CCACHE_DIR}")
file(REMOVE "$ENV{CCACHE_STATSLOG}")
set(header "${testRoot}/path with spaces/Probe.hpp")
set(pch "${header}.gch")
set(source "${testRoot}/Probe.cpp")
set(pchSource "${testRoot}/Probe.hpp.cpp")
file(WRITE "${header}" "#include <vector>\n")
file(WRITE "${source}" "int Count() { return std::vector<int>{1, 2, 3}.size(); }\n")
file(WRITE "${pchSource}" "/* Headers are supplied with -include. */\n")
# Input mtimes must precede the first ccache invocation, even on coarse filesystems.
execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
set(probeStandard "c++20")

function(compile_probe output compileSource)
	execute_process(
		COMMAND "${CMAKE_COMMAND}" -P "${sourceRoot}/mono.build/CompilerCache.cmake"
			"${cache}" "${sourceRoot}" -- "${compiler}" "-std=${probeStandard}" ${ARGN}
			-MD -MF "${testRoot}/Probe.d" -o "${output}" -c "${compileSource}"
		RESULT_VARIABLE result
		OUTPUT_VARIABLE standardOutput ERROR_VARIABLE standardError)
	if(NOT result STREQUAL "0")
		message(FATAL_ERROR "Probe compile failed: ${standardOutput}${standardError}")
	endif()
endfunction()

compile_probe("${pch}" "${pchSource}" -x c++-header -include "${header}")
compile_probe("${testRoot}/Probe.o" "${source}" -include "${header}")
file(READ "${pch}.sum" firstPch)
# The old output still exists here, reproducing a normal Ninja regeneration.
file(REMOVE "${testRoot}/Probe.o")
compile_probe("${pch}" "${pchSource}" -x c++-header -include "${header}")
file(READ "${pch}.sum" restoredPch)
compile_probe("${testRoot}/Probe.o" "${source}" -include "${header}")
if(NOT firstPch STREQUAL restoredPch)
	message(FATAL_ERROR "Rebuilding a .gch from the same headers changed its digest")
endif()
file(READ "$ENV{CCACHE_STATSLOG}" stats)
string(REGEX MATCHALL "\ndirect_cache_hit\n" hits "${stats}")
list(LENGTH hits hitCount)
if(NOT hitCount EQUAL 1 OR stats MATCHES "modified_input_file")
	message(FATAL_ERROR "Expected a direct hit for the consumer of a rebuilt .gch:\n${stats}")
endif()

# One digest and one set of objects for every checkout, as the two .gch files of
# mono_share_precompiled_headers need: the .gch bytes differ, generated headers
# name the checkout, and an edit to a header inside the .gch reaches its users
# although GCC leaves that header out of their dependency files.
set(sharedRoot "${testRoot}/shared pch")
file(REMOVE_RECURSE "${sharedRoot}")
set(ENV{CCACHE_DIR} "${sharedRoot}/cache")
set(ENV{CCACHE_STATSLOG} "${sharedRoot}/stats.log")
function(write_shared_checkout checkout value)
	set(root "${sharedRoot}/${checkout}")
	file(WRITE "${root}/vendor/Held.hpp" "#pragma once\n#include <vector>\n#define HELD ${value}\n")
	file(WRITE "${root}/build/cmake_pch.hxx" "#pragma GCC system_header\n#include \"${root}/vendor/Held.hpp\"\n")
	file(WRITE "${root}/build/cmake_pch.hxx.cxx" "/* Headers are supplied with -include. */\n")
	file(WRITE "${root}/Probe.cpp" "int Held() { return HELD + int(std::vector<int>{1}.size()); }\nconst char *Category = CATEGORY;\n")
	execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
endfunction()
# Compiles in the build directory, as Ninja does. `outcome` is what ccache counted.
function(compile_shared checkout output input outcome)
	set(root "${sharedRoot}/${checkout}")
	file(REMOVE "$ENV{CCACHE_STATSLOG}")
	execute_process(COMMAND "${CMAKE_COMMAND}" -P "${sourceRoot}/mono.build/CompilerCache.cmake"
		"${cache}" "${root}" -- "${compiler}" -std=c++20 -g -gsplit-dwarf "-ffile-prefix-map=${root}=."
		-Werror=invalid-pch ${ARGN} -include "${root}/build/cmake_pch.hxx"
		-MD -MT "${output}" -MF "${output}.d" -o "${output}" -c "${root}/${input}"
		WORKING_DIRECTORY "${root}/build"
		RESULT_VARIABLE status OUTPUT_VARIABLE standardOutput ERROR_VARIABLE standardError)
	if(NOT status STREQUAL "0")
		message(FATAL_ERROR "Shared .gch compile failed: ${standardOutput}${standardError}")
	endif()
	set(counted "")
	if(EXISTS "$ENV{CCACHE_STATSLOG}")
		file(READ "$ENV{CCACHE_STATSLOG}" counted)
	endif()
	if(outcome AND NOT counted MATCHES "\n${outcome}\n")
		message(FATAL_ERROR "${checkout}/${output}: expected ${outcome}:\n${counted}")
	endif()
	if(NOT outcome AND counted MATCHES "cache_(hit|miss)")
		message(FATAL_ERROR "A .gch went through the cache:\n${counted}")
	endif()
endfunction()
function(build_shared_pch checkout digest)
	compile_shared(${checkout} cmake_pch.hxx.gch build/cmake_pch.hxx.cxx "" -x c++-header)
	file(READ "${sharedRoot}/${checkout}/build/cmake_pch.hxx.gch.sum" text)
	set(${digest} "${text}" PARENT_SCOPE)
endfunction()
write_shared_checkout(one 1)
write_shared_checkout(second 1)
build_shared_pch(one digestOne)
# Two targets with different log categories take the same .gch.
compile_shared(one A.o Probe.cpp cache_miss "-DCATEGORY=\"a\"")
compile_shared(one B.o Probe.cpp cache_miss "-DCATEGORY=\"b\"")
file(READ "${sharedRoot}/one/build/A.o.d" dependencies)
if(dependencies MATCHES "Held\\.hpp")
	message(FATAL_ERROR "The consumer parsed the header instead of using the .gch")
endif()
build_shared_pch(one digestAgain)
compile_shared(one A.o Probe.cpp direct_cache_hit "-DCATEGORY=\"a\"")
build_shared_pch(second digestSecond)
compile_shared(second A.o Probe.cpp direct_cache_hit "-DCATEGORY=\"a\"")
compile_shared(second B.o Probe.cpp direct_cache_hit "-DCATEGORY=\"b\"")
if(NOT digestOne STREQUAL digestAgain OR NOT digestOne STREQUAL digestSecond)
	message(FATAL_ERROR "Checkouts disagree about one precompiled header: ${digestOne}${digestAgain}${digestSecond}")
endif()
write_shared_checkout(second 2)
build_shared_pch(second digestEdited)
if(digestEdited STREQUAL digestOne)
	message(FATAL_ERROR "An edited header kept the digest of its .gch")
endif()
compile_shared(second A.o Probe.cpp cache_miss "-DCATEGORY=\"a\"")
# A header saved while its .gch compiles may be missing from it, so no digest.
execute_process(COMMAND touch -d "1 hour" "${sharedRoot}/second/vendor/Held.hpp" COMMAND_ERROR_IS_FATAL ANY)
compile_shared(second cmake_pch.hxx.gch build/cmake_pch.hxx.cxx "" -x c++-header)
if(EXISTS "${sharedRoot}/second/build/cmake_pch.hxx.gch.sum")
	message(FATAL_ERROR "A .gch got a digest although a header changed during its compile")
endif()
message(STATUS "compiler-cache-check: one .gch digest across rebuilds and checkouts, and edits reach users")
set(ENV{CCACHE_DIR} "${testRoot}/cache")
set(ENV{CCACHE_STATSLOG} "${testRoot}/stats.log")

# SDL generates a C PCH through the same launcher.
find_program(cCompiler NAMES gcc REQUIRED)
set(compiler "${cCompiler}")
set(probeStandard "c17")
set(header "${testRoot}/path with spaces/Probe.h")
set(pch "${header}.gch")
set(source "${testRoot}/Probe.c")
set(pchSource "${testRoot}/Probe.h.c")
file(WRITE "${header}" "#include <stdint.h>\n")
file(WRITE "${source}" "uint32_t Count(void) { return 3; }\n")
file(WRITE "${pchSource}" "/* Headers are supplied with -include. */\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
compile_probe("${pch}" "${pchSource}" -x c-header -include "${header}")
compile_probe("${testRoot}/ProbeC.o" "${source}" -include "${header}")
file(READ "${pch}.sum" firstPch)
compile_probe("${pch}" "${pchSource}" -x c-header -include "${header}")
file(READ "${pch}.sum" restoredPch)
compile_probe("${testRoot}/ProbeC.o" "${source}" -include "${header}")
file(READ "$ENV{CCACHE_STATSLOG}" stats)
string(REGEX MATCHALL "\ndirect_cache_hit\n" hits "${stats}")
list(LENGTH hits hitCount)
if(NOT firstPch STREQUAL restoredPch OR NOT hitCount EQUAL 2 OR stats MATCHES "modified_input_file")
	message(FATAL_ERROR "Expected an unchanged C digest and a direct hit in both languages:\n${stats}")
endif()

# A warm cache must still notice edits and refuse invalid source.
file(WRITE "${source}" "#error intentional compiler-cache-check failure\n")
execute_process(
	COMMAND "${CMAKE_COMMAND}" -P "${sourceRoot}/mono.build/CompilerCache.cmake"
		"${cache}" "${sourceRoot}" -- "${compiler}" -include "${header}"
		-MD -MF "${testRoot}/Probe.d" -o "${testRoot}/Probe.o" -c "${source}"
	RESULT_VARIABLE failure OUTPUT_VARIABLE standardOutput ERROR_VARIABLE standardError)
if(failure STREQUAL "0" OR NOT standardError MATCHES "intentional compiler-cache-check failure")
	message(FATAL_ERROR "Launcher hid a compilation failure: ${standardOutput}${standardError}")
endif()
message(STATUS "compiler-cache-check: argument boundaries, C/C++ PCH hits, digests and errors verified")
