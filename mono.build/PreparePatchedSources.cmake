# Writes files of a pinned vendor tree, with the patches in
# mono.vendor/patches/<name> applied, to a directory of this build tree. Only the
# files the patches change, because the rest is built as upstream has it.
#
#   mono_prepare_patched_sources(<output> <name> <file>...)
#
# <output> is set to the directory, and each file has its own path below it. A
# patched header is found by the patched sources beside it and by nothing else,
# unless a target puts the directory on its include path.
function(mono_prepare_patched_sources output name)
	find_package(Git REQUIRED)
	set(source "${CMAKE_SOURCE_DIR}/mono.vendor/${name}")
	set(directory "${CMAKE_BINARY_DIR}/mono.vendor/${name}-patched")
	set(stage "${directory}/stage")
	file(GLOB patches CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/mono.vendor/patches/${name}/*.patch")
	if(NOT patches)
		message(FATAL_ERROR "mono.vendor/patches/${name} holds no patch, and the engine depends on it.")
	endif()
	set(inputs ${ARGN})
	list(TRANSFORM inputs PREPEND "${source}/")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		${patches} ${inputs} "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")

	# A Git hook exports variables that would point these commands at this
	# repository, and the ceiling keeps `git apply` from finding it by itself.
	execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --local-env-vars
		OUTPUT_VARIABLE variables OUTPUT_STRIP_TRAILING_WHITESPACE)
	string(REGEX REPLACE "\r?\n" ";" variables "${variables}")
	set(git "${CMAKE_COMMAND}" -E env)
	foreach(variable IN LISTS variables)
		list(APPEND git "--unset=${variable}")
	endforeach()

	file(REMOVE_RECURSE "${stage}")
	foreach(file IN LISTS ARGN)
		cmake_path(GET file PARENT_PATH folder)
		file(MAKE_DIRECTORY "${stage}/${folder}" "${directory}/${folder}")
		if(EXISTS "${source}/.git")
			# The commit and not the working file, so a local edit cannot leak in.
			execute_process(COMMAND ${git} "${GIT_EXECUTABLE}" -C "${source}" show "HEAD:${file}"
				OUTPUT_FILE "${stage}/${file}" RESULT_VARIABLE result)
			if(NOT result EQUAL 0)
				message(FATAL_ERROR "Could not read ${file} from the pinned commit of ${name}.")
			endif()
		else()
			file(COPY_FILE "${source}/${file}" "${stage}/${file}")
		endif()
	endforeach()
	foreach(patch IN LISTS patches)
		execute_process(
			COMMAND ${git} "GIT_CEILING_DIRECTORIES=${directory}" "${GIT_EXECUTABLE}"
				-c core.autocrlf=false apply "${patch}"
			WORKING_DIRECTORY "${stage}" RESULT_VARIABLE result)
		if(NOT result EQUAL 0)
			message(FATAL_ERROR "${patch} no longer applies to the pinned ${name}.")
		endif()
	endforeach()
	foreach(file IN LISTS ARGN)
		# Left alone when nothing changed, so a reconfigure does not rebuild it.
		file(COPY_FILE "${stage}/${file}" "${directory}/${file}" ONLY_IF_DIFFERENT)
	endforeach()
	file(REMOVE_RECURSE "${stage}")
	set(${output} "${directory}" PARENT_SCOPE)
endfunction()
