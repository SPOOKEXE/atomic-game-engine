# Writes the pinned quickjs.c, with the patches in mono.vendor/patches/quickjs
# applied, to a directory of this build tree. One file rather than the whole
# source tree, because the rest of QuickJS is built as upstream has it.
function(mono_prepare_patched_quickjs output)
	find_package(Git REQUIRED)
	set(source "${CMAKE_SOURCE_DIR}/mono.vendor/quickjs")
	set(directory "${CMAKE_BINARY_DIR}/mono.vendor/quickjs-patched")
	set(stage "${directory}/stage")
	file(GLOB patches CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/mono.vendor/patches/quickjs/*.patch")
	if(NOT patches)
		message(FATAL_ERROR "mono.vendor/patches/quickjs holds no patch. A script budget depends on it.")
	endif()
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		${patches} "${source}/quickjs.c" "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")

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
	file(MAKE_DIRECTORY "${stage}")
	if(EXISTS "${source}/.git")
		# The commit and not the working file, so a local edit cannot leak in.
		execute_process(COMMAND ${git} "${GIT_EXECUTABLE}" -C "${source}" show HEAD:quickjs.c
			OUTPUT_FILE "${stage}/quickjs.c" RESULT_VARIABLE result)
		if(NOT result EQUAL 0)
			message(FATAL_ERROR "Could not read quickjs.c from its pinned commit.")
		endif()
	else()
		file(COPY_FILE "${source}/quickjs.c" "${stage}/quickjs.c")
	endif()
	foreach(patch IN LISTS patches)
		execute_process(
			COMMAND ${git} "GIT_CEILING_DIRECTORIES=${directory}" "${GIT_EXECUTABLE}" apply "${patch}"
			WORKING_DIRECTORY "${stage}" RESULT_VARIABLE result)
		if(NOT result EQUAL 0)
			message(FATAL_ERROR "${patch} no longer applies to the pinned QuickJS.")
		endif()
	endforeach()
	# Left alone when nothing changed, so a reconfigure does not rebuild QuickJS.
	file(COPY_FILE "${stage}/quickjs.c" "${directory}/quickjs.c" ONLY_IF_DIFFERENT)
	file(REMOVE_RECURSE "${stage}")
	set(${output} "${directory}" PARENT_SCOPE)
endfunction()
