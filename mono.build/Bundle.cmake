# Puts what a program reads at run time inside the program, so that one file is all a
# person downloads.
#
#   mono_bundle_file(<source> <name>)       one more file every such program carries
#   mono_bundle_program(<target> [DEMOS])   makes a program carry them
#   mono_finish_bundle()                    once, after every module and program
#
# Two zip archives. `files.zip` has what the engine opens by path. `demos.zip` has the baked
# demo assets, which are large, and goes only into a program that runs demos. Every program
# of a build carries the same `files.zip`, so they share one unpacked folder.
# `engine::assets::OpenBundle` is the reading half.
#
# With MONO_SINGLE_FILE off nothing is packed and the files are staged beside the
# programs, where a changed shader or demo is picked up without a link.
#
# As a script it brings one archive up to date:
#
#   cmake -DLIST=<file of source|name lines> -DWORK=<dir> -DOUTPUT=<zip> -P Bundle.cmake
#   cmake -DTREE=<dir> -DPATTERNS=<globs> -DSHARED=<dir> -DOUTPUT=<zip> -P Bundle.cmake
#
# `SHARED` keeps archives by what is in them, so that only the first preset packs the demos.

if(NOT CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
	set(MONO_BUNDLE_FILES "${CMAKE_BINARY_DIR}/bundle/files.zip")
	set(MONO_BUNDLE_DEMOS "${CMAKE_BINARY_DIR}/bundle/demos.zip")
	set(MONO_BUNDLE_SCRIPT "${CMAKE_CURRENT_LIST_FILE}")

	function(mono_bundle_file source name)
		set_property(GLOBAL APPEND PROPERTY MONO_BUNDLE_ENTRIES "${source}|${name}")
	endfunction()

	function(mono_bundle_program target)
		cmake_parse_arguments(PARSE_ARGV 1 arg "DEMOS" "" "")
		if(NOT MONO_SINGLE_FILE)
			return()
		endif()
		set(archives "files=${MONO_BUNDLE_FILES}")
		if(arg_DEMOS)
			list(APPEND archives "demos=${MONO_BUNDLE_DEMOS}")
		endif()

		# Before 4.14 ccache does not see what `.incbin` reads, and would give back the
		# object that holds the old archive.
		set(text "")
		if(NOT WIN32 AND NOT APPLE)
			set(text "// ccache:disable\n")
		endif()
		set(paths "")
		foreach(archive IN LISTS archives)
			string(REGEX MATCH "^([a-z]+)=(.*)$" archive "${archive}")
			set(name "${CMAKE_MATCH_1}")
			set(path "${CMAKE_MATCH_2}")
			list(APPEND paths "${path}")
			if(WIN32)
				string(TOUPPER "${name}" upper)
				string(APPEND text "ATOMIC_${upper} RCDATA \"${path}\"\n")
			elseif(APPLE)
				target_link_options(${target} PRIVATE
					"LINKER:-sectcreate,__ATOMIC,__${name},${path}")
			else()
				# `.incbin` reads the file as it is assembled: no array of numbers for the
				# compiler to parse, which for the demos would be a gigabyte of source.
				string(APPEND text
					"asm(\".section .rodata.atomic_bundle_${name},\\\"a\\\"\\n\"\n"
					"\t\".balign 16\\n.globl atomic_bundle_${name}\\natomic_bundle_${name}:\\n\"\n"
					"\t\".incbin \\\"${path}\\\"\\n\"\n"
					"\t\".globl atomic_bundle_${name}_end\\natomic_bundle_${name}_end:\\n.byte 0\\n.previous\\n\");\n")
			endif()
		endforeach()

		if(APPLE)
			set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${paths})
		else()
			if(WIN32)
				set(source "${CMAKE_CURRENT_BINARY_DIR}/${target}-bundle.rc")
			else()
				set(source "${CMAKE_CURRENT_BINARY_DIR}/${target}-bundle.cpp")
			endif()
			file(CONFIGURE OUTPUT "${source}" CONTENT "${text}" @ONLY)
			target_sources(${target} PRIVATE "${source}")
			set_source_files_properties("${source}" PROPERTIES
				OBJECT_DEPENDS "${paths}"
				SKIP_UNITY_BUILD_INCLUSION ON
				SKIP_PRECOMPILE_HEADERS ON)
		endif()
		add_dependencies(${target} mono_bundle)
	endfunction()

	# Last, because a module that is configured later may add a file too.
	function(mono_finish_bundle)
		if(NOT MONO_SINGLE_FILE)
			return()
		endif()
		get_property(entries GLOBAL PROPERTY MONO_BUNDLE_ENTRIES)
		get_property(demos GLOBAL PROPERTY MONO_BUNDLE_DEMO_STAMP)
		# A file that is passed on alone still brings its licences.
		list(APPEND entries
			"${CMAKE_SOURCE_DIR}/LICENSE|licences/LICENSE"
			"${CMAKE_SOURCE_DIR}/docs/THIRD_PARTY_NOTICES.md|licences/THIRD_PARTY_NOTICES.md"
			"${CMAKE_SOURCE_DIR}/mono.vendor/THIRD_PARTY_NOTICES.md|licences/VENDOR_NOTICES.md")
		list(REMOVE_DUPLICATES entries)
		set(sources "${entries}")
		list(TRANSFORM sources REPLACE "\\|.*$" "")

		# Rewritten only when it changes: a file that is gone is in no DEPENDS list, so this
		# is what tells the build about it.
		list(JOIN entries "\n" listed)
		set(list_file "${CMAKE_BINARY_DIR}/bundle/files.txt")
		file(CONFIGURE OUTPUT "${list_file}" CONTENT "${listed}\n" @ONLY)
		add_custom_command(
			OUTPUT "${MONO_BUNDLE_FILES}"
			COMMAND ${CMAKE_COMMAND} "-DLIST=${list_file}" "-DWORK=${CMAKE_BINARY_DIR}/bundle/files"
				"-DOUTPUT=${MONO_BUNDLE_FILES}" -P "${MONO_BUNDLE_SCRIPT}"
			DEPENDS ${sources} "${list_file}" "${MONO_BUNDLE_SCRIPT}"
			COMMENT "Packing the files every program carries"
			VERBATIM)
		set(archives "${MONO_BUNDLE_FILES}")
		if(demos)
			add_custom_command(
				OUTPUT "${MONO_BUNDLE_DEMOS}"
				COMMAND ${CMAKE_COMMAND} "-DTREE=${MONO_STAGE_ROOT}/assets"
					"-DPATTERNS=demoassets/*|@*/demoassets/*"
					"-DSHARED=${CMAKE_SOURCE_DIR}/.cache/bundle"
					"-DOUTPUT=${MONO_BUNDLE_DEMOS}" -P "${MONO_BUNDLE_SCRIPT}"
				DEPENDS "${demos}" "${MONO_BUNDLE_SCRIPT}"
				COMMENT "Packing the demo assets"
				VERBATIM)
			list(APPEND archives "${MONO_BUNDLE_DEMOS}")
		endif()
		add_custom_target(mono_bundle DEPENDS ${archives})
		# What a program carries as source has to compile first.
		get_property(checks GLOBAL PROPERTY MONO_BUNDLE_CHECKS)
		if(checks)
			list(REMOVE_DUPLICATES checks)
			add_dependencies(mono_bundle ${checks})
		endif()
	endfunction()
	return()
endif()

cmake_minimum_required(VERSION 3.24)

if(LIST)
	# A mirror, because an archive stores a file under its path from one folder.
	set(TREE "${WORK}")
	set(names "")
	file(STRINGS "${LIST}" entries ENCODING UTF-8)
	foreach(entry IN LISTS entries)
		string(REGEX MATCH "^([^|]+)\\|(.+)$" entry "${entry}")
		set(source "${CMAKE_MATCH_1}")
		set(name "${CMAKE_MATCH_2}")
		list(APPEND names "${name}")
		get_filename_component(directory "${WORK}/${name}" DIRECTORY)
		file(MAKE_DIRECTORY "${directory}")
		file(COPY_FILE "${source}" "${WORK}/${name}" ONLY_IF_DIFFERENT)
	endforeach()
else()
	string(REPLACE "|" ";" patterns "${PATTERNS}")
	list(TRANSFORM patterns PREPEND "${TREE}/")
	file(GLOB_RECURSE names RELATIVE "${TREE}" ${patterns})
	# `@*/demoassets/*` recurses from the folder before the first wildcard.
	list(FILTER names INCLUDE REGEX "^(@[^/]+/)?demoassets/")
endif()
if(NOT names)
	message(FATAL_ERROR "Nothing to pack into ${OUTPUT}")
endif()

# Sorted and undated, so that a pack made again differs as little as it can.
list(SORT names)
list(JOIN names "\n" listed)
file(WRITE "${OUTPUT}.names" "${listed}\n")
get_filename_component(directory "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${directory}")

if(SHARED)
	file(SHA256 "${CMAKE_CURRENT_LIST_FILE}" recipe)
	set(contents "${CMAKE_VERSION} ${recipe}\n")
	foreach(name IN LISTS names)
		file(SHA256 "${TREE}/${name}" hash)
		string(APPEND contents "${hash} ${name}\n")
	endforeach()
	string(SHA256 key "${contents}")
	set(kept "${SHARED}/${key}.zip")
	if(EXISTS "${kept}")
		# A copy and not a link: each build compares the time of its own.
		file(COPY_FILE "${kept}" "${OUTPUT}.tmp")
		file(TOUCH "${OUTPUT}.tmp" "${kept}")
		file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
		file(REMOVE "${OUTPUT}.names")
		return()
	endif()
endif()

execute_process(
	COMMAND "${CMAKE_COMMAND}" -E tar cf "${OUTPUT}.tmp" --format=zip "--mtime=2000-01-01 00:00:00"
		"--files-from=${OUTPUT}.names"
	WORKING_DIRECTORY "${TREE}"
	RESULT_VARIABLE result)
if(NOT result EQUAL 0)
	message(FATAL_ERROR "Could not pack ${OUTPUT}")
endif()
file(REMOVE "${OUTPUT}.names")
if(SHARED)
	# The demos of two checkouts at most: each archive is hundreds of megabytes.
	file(MAKE_DIRECTORY "${SHARED}")
	file(GLOB others "${SHARED}/*.zip")
	set(newest "")
	foreach(other IN LISTS others)
		if(NOT newest OR "${other}" IS_NEWER_THAN "${newest}")
			set(newest "${other}")
		endif()
	endforeach()
	list(REMOVE_ITEM others "${newest}")
	if(others)
		file(REMOVE ${others})
	endif()
	string(RANDOM LENGTH 8 unique)
	file(COPY_FILE "${OUTPUT}.tmp" "${SHARED}/${unique}.tmp")
	file(RENAME "${SHARED}/${unique}.tmp" "${kept}")
endif()
file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
