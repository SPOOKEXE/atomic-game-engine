# Bakes the `assets/` folder of every built-in demo into the assets tree every
# program resolves `demoassets/<demo>/<file>` names from.
#
#   include("${CMAKE_SOURCE_DIR}/mono.build/DemoAssets.cmake")
#   mono_stage_demo_assets(stamp SOURCE <dir> STAGE <dir> WORK <dir> CACHE <dir>)
#
# One bake for all demos. The cook cache decides what is cooked again, so a
# rebuilt `assetc` or one changed file costs reading and hashing the rest.
#
# As a script it brings the mirror up to date, which is the first build step:
#
#   cmake -DSOURCE=<dir> -DFILES=<list file> -DMIRROR=<dir> -P DemoAssets.cmake

# What may ship. A named list, so notes and caches beside the assets neither ship
# nor configure the build again when they change.
set(MONO_DEMO_ASSET_EXTENSIONS
	glb gltf bin fbx obj mtl
	png jpg jpeg bmp gif svg psd atex
	mat flipbook imagegraph glsl
	wav ogg flac mp3
	mpg mpeg planet)

# The assets of every demo, relative to `root`. What makes them lies outside of
# the `assets/` folders.
function(_mono_demo_asset_files out root)
	set(patterns)
	foreach(extension IN LISTS MONO_DEMO_ASSET_EXTENSIONS)
		list(APPEND patterns "${root}/*/assets/*.${extension}")
	endforeach()
	file(GLOB_RECURSE files CONFIGURE_DEPENDS RELATIVE "${root}" ${patterns})
	list(FILTER files INCLUDE REGEX "^[^/]+/assets/")
	list(FILTER files EXCLUDE REGEX "(^|/)\\.")
	list(SORT files)
	set(${out} "${files}" PARENT_SCOPE)
endfunction()

function(mono_stage_demo_assets out)
	cmake_parse_arguments(PARSE_ARGV 1 arg "" "SOURCE;STAGE;WORK;CACHE" "")

	_mono_demo_asset_files(files "${arg_SOURCE}")
	set(inputs "${files}")
	list(TRANSFORM inputs PREPEND "${arg_SOURCE}/")

	# Asked once and without a watch: it is advice, not an input.
	file(GLOB_RECURSE strays RELATIVE "${arg_SOURCE}" "${arg_SOURCE}/*/assets/*")
	list(FILTER strays INCLUDE REGEX "^[^/]+/assets/")
	list(FILTER strays EXCLUDE REGEX "(^|/)\\.|\\.md$")
	if(files)
		list(REMOVE_ITEM strays ${files})
	endif()
	foreach(stray IN LISTS strays)
		message(WARNING "${stray} is of no kind a demo ships, so it is left out. "
			"docs/engine/DEMO_ASSETS.md lists the kinds.")
	endforeach()

	# Rewritten only when it changes. A removed source is in no DEPENDS list, so
	# this file is what tells the build about it.
	set(list_file "${arg_WORK}/files.txt")
	list(JOIN files "\n" listed)
	file(CONFIGURE OUTPUT "${list_file}" CONTENT "${listed}\n" @ONLY)

	# Beside what it stands for, so a deleted assets tree is baked again.
	set(stamp "${arg_STAGE}/demoassets.stamp")
	add_custom_command(
		OUTPUT "${stamp}"
		COMMAND ${CMAKE_COMMAND}
			"-DSOURCE=${arg_SOURCE}" "-DFILES=${list_file}" "-DMIRROR=${arg_WORK}/mirror"
			-P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
		# Its ledger names only what it wrote, so everything else in the shared
		# assets tree is safe from it.
		COMMAND assetc
			--input "${arg_WORK}/mirror"
			--output "${arg_STAGE}"
			--cache "${arg_CACHE}"
			--model-size 0
			--shrink-maps 2
			--quiet
		COMMAND ${CMAKE_COMMAND} -E touch "${stamp}"
		DEPENDS assetc ${inputs} "${list_file}" "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
		COMMENT "Baking the assets of the built-in demos"
		VERBATIM)
	set(${out} "${stamp}" PARENT_SCOPE)
endfunction()

if(NOT CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
	return()
endif()

# The mirror puts `<demo>/assets/<file>` at `demoassets/<demo>/<file>`, because a
# baked mesh or material names its pictures by their path from the input folder.
file(STRINGS "${FILES}" files ENCODING UTF-8)
set(wanted)
foreach(source IN LISTS files)
	string(REGEX REPLACE "^([^/]+)/assets/" "demoassets/\\1/" name "${source}")
	list(APPEND wanted "${name}")
	get_filename_component(directory "${MIRROR}/${name}" DIRECTORY)
	file(MAKE_DIRECTORY "${directory}")
	file(COPY_FILE "${SOURCE}/${source}" "${MIRROR}/${name}" ONLY_IF_DIFFERENT)
endforeach()
file(MAKE_DIRECTORY "${MIRROR}")
file(GLOB_RECURSE held RELATIVE "${MIRROR}" "${MIRROR}/*")
if(wanted)
	list(REMOVE_ITEM held ${wanted})
endif()
foreach(name IN LISTS held)
	file(REMOVE "${MIRROR}/${name}")
endforeach()
