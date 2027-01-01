include_guard(GLOBAL)

# The SDL of a browser build: 3.6's WebGPU backend, which the desktop pin does not have yet.
# Desktop programs keep the pinned release, and this goes away when that pin reaches 3.6.
#
# `just browser-setup` fetches the commit into the submodule's own object store, so the
# checkout stays at the desktop pin. Every patch in mono.vendor/patches/sdl-browser is applied,
# in name order, to a copy in .cache/vendor/sdl that is named after what it is made of.
set(MONO_SDL_BROWSER_COMMIT 280c04af1645d52b49c59f16d0bf767f5c015a93) # preview-3.5.2

function(mono_prepare_sdl_browser root output revision_output)
	find_package(Git REQUIRED)
	set(git "${CMAKE_COMMAND}" -E env --unset=GIT_DIR --unset=GIT_WORK_TREE --unset=GIT_INDEX_FILE
		--unset=GIT_PREFIX "${GIT_EXECUTABLE}")
	set(source "${root}/mono.vendor/sdl")
	file(GLOB patches CONFIGURE_DEPENDS "${root}/mono.vendor/patches/sdl-browser/*.patch")
	list(SORT patches)
	set_property(DIRECTORY "${root}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${patches})

	set(ingredients "${MONO_SDL_BROWSER_COMMIT}\n")
	foreach(patch IN LISTS patches)
		file(SHA256 "${patch}" hash)
		string(APPEND ingredients "${hash}\n")
	endforeach()
	string(SHA256 key "${ingredients}")
	string(SUBSTRING "${key}" 0 16 key)
	set(cache "${root}/.cache/vendor/sdl")
	set(destination "${cache}/browser-${key}")
	set(${output} "${destination}" PARENT_SCOPE)
	set(${revision_output} "SDL-g${MONO_SDL_BROWSER_COMMIT}-atomic-${key}" PARENT_SCOPE)

	file(MAKE_DIRECTORY "${cache}")
	file(LOCK "${cache}/prepare.lock" GUARD FUNCTION TIMEOUT 60)
	if(EXISTS "${destination}/CMakeLists.txt")
		return()
	endif()
	execute_process(COMMAND ${git} -C "${source}" cat-file -e "${MONO_SDL_BROWSER_COMMIT}^{commit}"
		RESULT_VARIABLE result ERROR_QUIET)
	if(NOT result EQUAL 0)
		message(FATAL_ERROR "The browser build's SDL is not fetched. Run just browser-setup.")
	endif()
	set(staging "${cache}/.browser-${key}")
	set(archive "${cache}/.browser-${key}.tar")
	file(REMOVE_RECURSE "${staging}")
	file(MAKE_DIRECTORY "${staging}")
	execute_process(COMMAND ${git} -c core.autocrlf=false -C "${source}" archive --format=tar "--output=${archive}"
		"${MONO_SDL_BROWSER_COMMIT}" COMMAND_ERROR_IS_FATAL ANY)
	file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${staging}" TOUCH)
	file(REMOVE "${archive}")
	foreach(patch IN LISTS patches)
		execute_process(COMMAND ${git} -c core.autocrlf=false -C "${root}" apply --whitespace=nowarn
				"--directory=.cache/vendor/sdl/.browser-${key}" "${patch}"
			RESULT_VARIABLE result ERROR_VARIABLE error)
		if(NOT result EQUAL 0)
			file(REMOVE_RECURSE "${staging}")
			message(FATAL_ERROR "${patch} no longer applies to ${MONO_SDL_BROWSER_COMMIT}: ${error}")
		endif()
	endforeach()
	file(RENAME "${staging}" "${destination}")
	message(STATUS "Prepared the browser build's SDL at ${destination}")
endfunction()
