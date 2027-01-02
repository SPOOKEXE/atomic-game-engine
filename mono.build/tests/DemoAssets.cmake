# Runs the real DemoAssets step with a real assetc over a small tree of demos.
#
#   cmake -DMONO_TEST_ROOT=<build tree> -P mono.build/tests/DemoAssets.cmake
if(NOT DEFINED MONO_TEST_ROOT)
	message(FATAL_ERROR "Set MONO_TEST_ROOT to a build tree that holds tools/assetc")
endif()
get_filename_component(sourceRoot "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
get_filename_component(toolRoot "${MONO_TEST_ROOT}/tools" ABSOLUTE)
get_filename_component(testRoot "${MONO_TEST_ROOT}/demo-assets-test" ABSOLUTE)
find_program(assetc assetc PATHS "${toolRoot}" NO_DEFAULT_PATH REQUIRED)
file(REMOVE_RECURSE "${testRoot}")
set(fixture "${testRoot}/source with spaces")
set(packs "${fixture}/builtin_demos")
set(build "${testRoot}/build")
set(staged "${build}/assets/demoassets")

set(triangle "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nf 1/1 2/2 3/3\n")
file(WRITE "${packs}/one/assets/tri.obj" "${triangle}")
file(WRITE "${packs}/one/assets/deep/hum.wav" "a sound is copied as it is")
file(WRITE "${packs}/two/assets/tri.obj" "${triangle}")
file(WRITE "${packs}/one/assets/dot.svg"
	"<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'><rect width='8' height='8' fill='red'/></svg>")
file(WRITE "${packs}/one/assets/dot.mat" "color = dot.svg\n")
# None of these are assets.
file(WRITE "${packs}/one/source/draft.obj" "${triangle}")
file(WRITE "${packs}/shared/tools/shared.obj" "${triangle}")
file(WRITE "${packs}/one/assets/.hidden/tri.obj" "${triangle}")
file(WRITE "${packs}/README.md" "notes")
file(WRITE "${packs}/one/assets/README.md" "notes")
file(WRITE "${packs}/one/assets/stray.xyz" "unknown")
# The tool is a copy, so the test can make it look rebuilt.
file(COPY "${assetc}" DESTINATION "${testRoot}/bin")
get_filename_component(assetcName "${assetc}" NAME)

file(WRITE "${fixture}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.24)
project(DemoAssetsProbe LANGUAGES NONE)
add_executable(assetc IMPORTED)
set_target_properties(assetc PROPERTIES IMPORTED_LOCATION "${ASSETC}")
include("${MONO_SOURCE_ROOT}/mono.build/DemoAssets.cmake")
mono_stage_demo_assets(stamp
	SOURCE "${CMAKE_SOURCE_DIR}/builtin_demos"
	STAGE "${CMAKE_BINARY_DIR}/assets"
	WORK "${CMAKE_BINARY_DIR}/work"
	CACHE "${CMAKE_BINARY_DIR}/cache")
add_custom_target(everything ALL DEPENDS "${stamp}")
]=])

function(build_packs label)
	execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}"
		RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
	if(NOT result EQUAL 0)
		message(FATAL_ERROR "${label} failed:\n${output}")
	endif()
	set(output "${output}" PARENT_SCOPE)
endfunction()

function(expect_staged label)
	file(GLOB_RECURSE found RELATIVE "${staged}" "${staged}/*")
	list(SORT found)
	set(wanted ${ARGN})
	list(SORT wanted)
	if(NOT "${found}" STREQUAL "${wanted}")
		message(FATAL_ERROR "${label}: staged '${found}' and not '${wanted}'")
	endif()
endfunction()

function(expect_output label pattern)
	if(NOT output MATCHES "${pattern}")
		message(FATAL_ERROR "${label}: no '${pattern}' in\n${output}")
	endif()
endfunction()

execute_process(
	COMMAND "${CMAKE_COMMAND}" -G Ninja -S "${fixture}" -B "${build}"
		"-DASSETC=${testRoot}/bin/${assetcName}" "-DMONO_SOURCE_ROOT=${sourceRoot}"
	RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(NOT result EQUAL 0)
	message(FATAL_ERROR "configure failed:\n${output}")
endif()
expect_output("configure" "stray.xyz")
if(output MATCHES "draft|shared|hidden|README")
	message(FATAL_ERROR "configure warned about a file that is meant to be there:\n${output}")
endif()

build_packs("first build")
expect_staged("first build"
	one/tri.amesh one/deep/hum.wav one/dot.atex one/dot.amat two/tri.amesh)
file(STRINGS "${staged}/one/dot.amat" material REGEX "demoassets/one/dot.atex")
if(NOT material)
	message(FATAL_ERROR "a baked material does not name its picture by its whole name")
endif()

build_packs("unchanged build")
expect_output("unchanged build" "no work to do")

# Lets the clock pass the last build. An edit inside its tick is not newer than
# the stamp, and ninja would leave it out.
function(let_time_pass)
	execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1.1)
endfunction()

# Another build step stages beside the packs. Nothing here may take that away.
file(WRITE "${build}/assets/examples/other.txt" "not ours")
let_time_pass()
file(TOUCH "${testRoot}/bin/${assetcName}")
build_packs("build with a relinked tool")
expect_output("build with a relinked tool" "0 source.s. cooked, 5 reused; 0 file.s. written")

let_time_pass()
file(APPEND "${packs}/two/assets/tri.obj" "v 2 2 2\nf 1/1 2/2 4/3\n")
build_packs("build after an edit")
expect_output("build after an edit" "1 source.s. cooked, 4 reused; 1 file.s. written")

let_time_pass()
file(REMOVE "${packs}/one/assets/tri.obj")
file(WRITE "${packs}/three/assets/tri.obj" "${triangle}")
build_packs("build after a removal")
expect_staged("build after a removal"
	one/deep/hum.wav one/dot.atex one/dot.amat two/tri.amesh three/tri.amesh)

let_time_pass()
file(REMOVE_RECURSE "${packs}")
file(MAKE_DIRECTORY "${packs}")
build_packs("build with no pack")
expect_staged("build with no pack")
if(NOT EXISTS "${build}/assets/examples/other.txt")
	message(FATAL_ERROR "the bake removed a file it did not write")
endif()
file(REMOVE_RECURSE "${testRoot}")
message(STATUS "DemoAssets: every step matched")
